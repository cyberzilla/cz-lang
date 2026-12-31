# Changelog — Cz-lang

## [8.5.0] - 2026-12-31

**Cz-lang v8.5.0 — Zero-NDK/Zero-Gradle Android APKs, `call_ptr` / COM Vtables, Cross-OS Desktop Shell & Pure-Cz Codec Suite (`73` Embedded Modules, `72` Golden Tests)**:
- **Android targets (`android-arm64`, `android-x64`) & zero-NDK/zero-Gradle APK pipeline**:
  - Added `--target=android-arm64` and `--target=android-x64` in `src/driver/build.c` / `src/main.c` (`ir.is_android` in `src/ir/ir.h`).
  - Emits **16 KB (`0x4000`) page-aligned** Bionic `ELF64` `.so` (`PT_LOAD` aligned for Android 15+/16+, default `libc.so`, `DT_SONAME`, `liblog.so`) and `/system/bin/linker64` `PT_INTERP` for non-`.so` executables.
  - Added [`scripts/build_apk.ps1`](scripts/build_apk.ps1) (`cz.exe` → `javac` → `d8` → `aapt2` → uncompressed `.so` zip → `zipalign -P 16` → `apksigner` v2+v3) and sample [`examples/android_hello/main.cz`](examples/android_hello/main.cz).
  - **Verified live on a physical ARM64 Android device** (`~136 KB` dual-ABI APK, `Hello from Cz-lang ARM64 (zero-NDK)!`, `czAdd(19, 23) = 42`). Note: currently uses auto-generated debug keystore and `d8` without `--release`.
- **Indirect function pointer calls (`call_ptr` / `IR_CALL_IND`)**:
  - Added `call_ptr(fn_ptr, ...args)` across `sema_expr.c`, `ir.h`, `ir_gen.c`, `ir_opt.c`, `regalloc.c`, `direct_buf.c` (x64 Win/Linux), `direct_elf_arm64.c`, `direct_x86.c`, and text asm emitters (`emit_x64_win.c`, `emit_x64_linux.c`, `emit_arm64.c`), with safe handling on `wasm32` and preview VMs.
- **New embedded stdlib modules (`std/com.cz` & `std/desktop.cz`, total `73` modules)**:
  - [`std/com.cz`](std/com.cz): `Guid`, `guid_eq`, `guid_format_braced`, `HRESULT` constants, `iid_iunknown`/`iid_iclassfactory`, COM vtable helpers (`com_vtbl_slot`, `com_query_interface`, `com_add_ref`, `com_release`), and Windows `ole32.dll`/`advapi32.dll`/`shell32.dll` (`CoInitializeEx`, `CoCreateInstance`, `CoTaskMemAlloc`/`Free`, per-user `HKCU` `InprocServer32` registration helpers).
  - [`std/desktop.cz`](std/desktop.cz): Windows `ShellExecuteA` (`desktop_open`, `desktop_reveal`), Linux shell-free `fork`+`execvp("xdg-open")`, Android `liblog.so` (`android_log_info`), macOS stub.
  - Added golden test [`tests/golden/72_std_com_desktop.cz`](tests/golden/72_std_com_desktop.cz) (Windows PE64 + Linux ELF64 ASan/UBSan).
- **Earlier `v8.5.0` codec & shared-library milestones (on `main`)**:
  - Native shared libraries (`.dll`/`.so`/`.dylib`) with `--mode=dll|so|dylib|shared`, `--exports=`, and companion `.def` files.
  - Pure-Cz compression & archive codec suite: `codec_common`, `xxh64`, `deflate`, `bzip2`, `zstd`, `lzma2` (with cross-chunk stream position & `reset_mode == 1` fix), full RFC 7932 `brotli` decoder + `brotli_dict`, `ppmd7` (7-Zip PPMdH), `ppmd8`, and `rar_common`/`rar1`/`rar2`/`rar3`/`rar5` (`70`–`71` golden tests).
  - Conditional compilation `#if` inside function blocks, Darwin time/dir syscalls, and `src/driver/embedded_std.h` comment stripping.

## [7.7.0] - 2026-12-30

**Cz-lang v7.7.0 — `wasm32` Aggregate-Return Fix & Full `--bindgen` Parity (`initSync`, `str` Return, JSON & Host Stubs)**:
- **Critical bug fix in [`src/backend/direct_wasm32.c`](src/backend/direct_wasm32.c)**: `IR_CALL` and `IR_EXTERN_CALL` now copy aggregate return values (`struct`, `str`, `enum`, `array`) from the returned pointer into the caller's own stack frame via a dedicated `tmp_local` slot instead of leaving the caller reading uninitialized memory or an aliased popped callee frame (previously broke `var sb = strbuf_init(...)` and `str`-returning calls on `wasm32`).
- **Completed `--bindgen` ergonomics in [`src/backend/direct_wasm32_bindgen.c`](src/backend/direct_wasm32_bindgen.c)**:
  - Added synchronous **`initSync(source, imports?)`** alongside async `init()`.
  - Functions returning `str` now automatically decode `{ ptr, len }` into native JS `string` values (`.d.ts` return type is `string`).
  - Added `readJson<T>()`, `writeJson()`, and zero-copy `viewBytes(ptr, len)` helpers.
  - Auto-wires default stubs for custom `extern "env"` imports (including `cz_env_now` and `cz_env_host`).
- **New example**: [`examples/wasm_rle_svg_demo.cz`](examples/wasm_rle_svg_demo.cz) (`14,120 B` `.wasm`, `6,117 B` `.js`, `2,425 B` `.d.ts`) — exercises `engine_version()`, `is_eval_only()`, `inspect_license()`, `activate_license()`, `clear_license()`, and horizontal RLE RGBA → SVG `vectorize_rgba()` using `std.json` and `std.strbuf`.
- **Tests**: added `v7.7.0` `wasm_rle_svg_demo.cz` `initSync` + `str` return + `std.strbuf` + `std.json` verification to [`tests/verify_release.ps1`](tests/verify_release.ps1).

## [7.6.0] - 2026-12-30

**Cz-lang v7.6.0 — Built-in Zero-Dependency `wasm32` `--bindgen` (JS ES Module + TypeScript `.d.ts`)**:
- **New backend generator [`src/backend/direct_wasm32_bindgen.c`](src/backend/direct_wasm32_bindgen.c)** + CLI flag **`--bindgen`** (`src/main.c`, `src/driver/build.{h,c}`, `src/backend/direct_emit.h`): emits `<out>.js` (zero-dependency ES module for browsers, Deno, Bun, embedded WebViews, and Node.js) and `<out>.d.ts` (TypeScript definitions) straight from `IrModule` with no Rust, `wasm-bindgen`, `npm`, or Node.js required.
- **WASM linear-memory allocator ([`src/backend/direct_wasm32.c`](src/backend/direct_wasm32.c))**: exports immutable `__heap_base`, aligned bump allocator `__cz_alloc(size, align)` (with overflow guard & auto `memory.grow`), and `__cz_heap_reset()` alongside `memory` and all user functions.
- **Automatic marshaling & host stubs**: converts `bool` ↔ `boolean`, `i64`/`u64` ↔ `bigint`, `str` ↔ UTF-8 string (`TextEncoder`/`TextDecoder` + `{ ptr, len }` header in linear memory), and `*T`/`ptr` ↔ `number | Uint8Array`; auto-wires `env` and `wasi_snapshot_preview1` (`fd_write`) stubs with caller override support; throws `RangeError` if `__cz_alloc` fails on OOM.
- **New example**: [`examples/wasm_bindgen_demo.cz`](examples/wasm_bindgen_demo.cz) (`857 B` `.wasm`, `3.5 KB` `.js`, `948 B` `.d.ts`).
- **Tests**: added `v7.6.0` `--bindgen` verification to [`tests/verify_release.ps1`](tests/verify_release.ps1) (validates `add_i32`, `calc_fee`, `is_even`, `str_len_sum`, `byte_checksum`, `main`, `env.log_i64`, `resetHeap`, and `memory.grow`).

## [7.5.0] - 2026-12-30

**Cz-lang v7.5.0 — Cross-Platform WebView Module (`std/webview.cz`, 46 Embedded Modules) & Loopback JS↔Cz IPC**:
- **New embedded module [`std/webview.cz`](std/webview.cz)** (46 total, 0 B overhead when unused via `ir_shake_unused()`, compiles cleanly on all 7 targets: `win-x64`, `win-x86`, `win-arm64`, `linux-x64`, `linux-x86`, `linux-arm64`, `wasm32`):
  - **Windows runtime discovery** (mirrors `FindWebView2Runtime()` / `LocateRuntimeDll()` from `czwebview.c`): checks `WebView2Loader.dll` next to the executable first, then EdgeUpdate Registry keys (`HKLM`/`HKCU`, `KEY_WOW64_32KEY`/`KEY_WOW64_64KEY`) for `EmbeddedBrowserWebView.dll` with architecture-aware selection (`x64`, `x86`, `arm64`). Verified live against WebView2 Runtime `159.0.4402.78`.
  - **Linux runtime discovery** (zero-libc via raw `openat` syscall): probes multiarch `libwebkit2gtk-4.1.so.0` / `libwebkit2gtk-4.0.so.0` and Chromium/Chrome/Edge/Firefox app-mode binaries.
  - **Safe shell-free app-window launcher**: `wv_open_url` (rejects quotes & control chars), `wv_write_temp_html`, `wv_open_html` using `CreateProcessW` (+ `ShellExecuteW` fallback) on Windows and `fork`+`execvp` on Linux.
  - **Two-way JS ↔ Cz-lang IPC (`WvBridge`)**: loopback-only `127.0.0.1` HTTP bridge (`net_tcp_listen_loopback` added to `std/net.cz`) with `wv_bridge_start`, `wv_bridge_poll`, `wv_bridge_send_html` (no 1 KB cap), `wv_bridge_reply_text`, `wv_bridge_reply_json`, and `wv_bridge_js_helper()` (`window.cz.send` / `sendJSON` / `close`).
  - **WebAssembly (`wasm32`)**: clean API-compatible stub (`WV_BACKEND_NONE`, `wv_is_available() == false`).
- **New demo**: [`examples/webview_demo.cz`](examples/webview_demo.cz).
- **Updated release checks**: added `v7.5.0` cross-platform WebView runtime discovery and live loopback IPC checks across `win-x64`, `win-x86`, `win-arm64`, `linux-x64`, `linux-x86` (`qemu-i386`), `linux-arm64` (`qemu-aarch64`), and `wasm32`.

## [7.4.0] - 2026-12-30

**Cz-lang v7.4.0 — Title Bar Styles, Window Types & Min/Max/Close Button Controls (Windows & Linux)** release:
- **Single source of truth `CZ_WF_*` in `src/common/ui_theme.h`**: supports declarative `window(...)` properties in `*.czi`:
  - `style`: `"normal"`, `"fixed"`/`"fixed_dialog"`, `"dialog"`, `"resize_dialog"`/`"sizable_dialog"`, `"tool"`/`"toolbox"`, `"frameless"`/`"none"`.
  - Boolean overrides per button & behavior: `resize`, `minimize`, `maximize`, `close`, `topmost`.
- **Windows** (`direct_pe64.c`, `direct_pe32.c`, `pal/win/cz_ui_win.c`, `emit_x64_win.c`, `src/driver/preview.c`): maps styles to `WS_CAPTION`/`WS_SYSMENU`/`WS_THICKFRAME`/`WS_MINIMIZEBOX`/`WS_MAXIMIZEBOX`/`WS_POPUP`, `WS_EX_DLGMODALFRAME`, `WS_EX_TOOLWINDOW`, `WS_EX_TOPMOST`, `AdjustWindowRectEx`, `CS_NOCLOSE`, `EnableMenuItem(SC_CLOSE, MF_GRAYED)`, and a `WM_CLOSE` guard. The `pad1` field in `CzUiWindowDesc` was renamed to `win_flags` without changing the ABI (`sizeof == 48 B`).
- **Linux** (`src/driver/ui_cairo_linux.h`, `src/driver/preview_linux.c`, `direct_elf_x64_cairo.c`, `direct_elf_x86_cairo.c`, `direct_elf_arm64_cairo.c`): sends `_MOTIF_WM_HINTS`, `WM_NORMAL_HINTS` (min=max when `resize: false`), `_NET_WM_WINDOW_TYPE` (`DIALOG`/`UTILITY`), `_NET_WM_STATE_ABOVE` (when `topmost: true`), and ignores `WM_DELETE_WINDOW` when `close: false`.

## [7.3.1] - 2026-12-30

**Cz-lang v7.3.1 — Title Bar & Taskbar Icons (Windows & Linux)** patch release:
- **Windows (`direct_pe64.c`, `direct_pe32.c`, `pal/win/cz_ui_win.c`, `src/driver/preview.c`, `src/driver/design.c`)**: sets `wc.hIcon` (32×32), `wc.hIconSm` (16×16), and `WM_SETICON` (`ICON_BIG` & `ICON_SMALL`) directly from the `RT_GROUP_ICON` id `1` resource (`LoadImageA`/`LoadImageW`), with a `CreateDIBSection` + `CreateIconIndirect` sapphire-blue `"CZ"` badge fallback for `cz_ui_win.c` (when `.rsrc` is absent), `cz preview`, and `cz design`.
- **Linux (`src/driver/ui_cairo_linux.h`, `src/driver/preview_linux.c`, `src/driver/design.c`)**: adds `cz_cairo_set_window_icon()` (`XChangeProperty(_NET_WM_ICON, CARDINAL, 32)` with LP64/ILP32 ABI-safe `unsigned long`) and raw X11 `ChangeProperty(_NET_WM_ICON)` dispatch in `cz preview` (Cairo & wire) and `cz design` (Cairo & wire).

## [7.3.0] - 2026-12-30

**Cz-lang v7.3.0 — Daily-Driver Upgrade (`cz pkg` DNS/HTTPS/git, PE64 CodeView/PDB v7.0, `std/sched.cz`, `table` Widget & Inline UI Parity)** release:

### Package Manager & Icon Validation (`src/driver/pkg.c`, `src/backend/direct_rsrc.{h,c}`, `src/driver/build.c`)
- **DNS resolution (`getaddrinfo` IPv4/IPv6)** in `cz pkg fetch http://...` (previously only literal IPv4 via `inet_pton`).
- **`https://` support** in `cz pkg fetch` via a shell-free `curl` subprocess (`CreateProcessA` / `fork+execvp`).
- **Git dependencies** (`cz pkg add <name> --git=<url> [--ref=<branch|tag|sha>]`) with commit SHA pinning in `cz.lock` (`git:<url>@<sha>`) and strict validation for corrupt `--icon=` files (`error[CZ076]`).

### Native Windows Debug Info (`src/backend/direct_pdb.{h,c}`, `src/backend/direct_pe64.c`)
- Adds the **`-g` / `--debug`** flag, embedding an **`IMAGE_DEBUG_TYPE_CODEVIEW` (`RSDS`)** debug directory in PE64 and generating a GUID-matched **PDB v7.0 (MSF 7.00)** file with function symbols (`S_PUB32`), string table, file checksums, section headers, and C13 line mappings (`DEBUG_S_LINES`).

### Cooperative Scheduler (`std/sched.cz` — 45 embedded modules)
- Adds zero-allocation `std/sched.cz` (zero overhead when not imported): `SchedLoop`, `SchedTask`, timers (`sched_spawn_after_ms`, `sched_spawn_interval_ms`, `sched_nearest_wait_ms`), I/O readiness (`sched_wait_fd`, `sched_wake_fd`), cancellation (`sched_cancel`), and the ring channel `SchedChanI64`.

### `table` Widget & Inline UI Parity
- Adds the **`table`** widget (data grid with header, zebra striping, click/arrow selection, and scrolling) in `pal/win/cz_ui_win.c`, `src/driver/preview.c`, `src/driver/preview_linux.c`, `src/driver/design.c`, `src/backend/direct_buf.c`, `emit_x64_win.c`, `direct_pe64.c`, `direct_pe32.c`, and the Linux Cairo emitters (`x64`/`x86`/`arm64`).
- Inline keyboard parity: `VK_UP`/`VK_DOWN` on focused `list`/`table` and `Ctrl+Backspace` (`0x7F`) clear in `direct_pe64.c` & `direct_pe32.c`, plus `table` included in the `Tab` focus cycle.

## [7.2.0] - 2026-12-30

**Cz-lang v7.2.0 — Targeted Stdlib Audit Fix (`hex_nibble`), `warn[CZ105]` GUI Guard, Custom App Metadata/Icon (`.ico` & `cz.toml`) & `--no-rsrc`** release: results of a targeted audit across 44 `std/*.cz` modules and all `examples/` samples.

### Targeted Audit Findings & Fixes
- **Cross-module symbol collision (`std/encoding.cz` vs `std/fmt.cz`)**: `hex_nibble` was previously defined in both modules, so importing all 44 `std/*.cz` modules together failed with `error[CZ022]`. The uppercase helper in [`std/fmt.cz`](std/fmt.cz) was renamed to `fmt_hex_nibble`. After the fix, **all 44 `std/*.cz` modules imported together compile cleanly (`rc=0`) across all six native targets** (`win-x64`, `win-x86`, `win-arm64`, `linux-x64`, `linux-x86`, `linux-arm64`), 14/14 `win-x64` examples, and 2/2 `wasm32` examples.
- **`warn[CZ105]` in [`src/driver/build.c`](src/driver/build.c)**: the compiler now explicitly warns if a GUI file (`use ui`) defines `fn main()`, which would bypass `cz_ui_run()` in `--direct` mode.

### Metadata, Custom Icon & `--no-rsrc` (`direct_rsrc.c`, `build.{h,c}`, `main.c`, `ir.h`)
- Adds CLI flags & `cz.toml` keys:
  - **`--no-rsrc`** (`rsrc = false`): skips the `.rsrc` section (Windows) & `.desktop`/`.svg` files (Linux), shrinking the minimal CLI binary back down to **`2,048 B`**.
  - **`--app-name=<name>`** (`name = "..."`), **`--app-version=<x.y.z.w>`** (`version = "..."`), **`--company=<name>`** (`company = "..."`): populates `VS_VERSIONINFO` (`dwFileVersionMS/LS` + strings), `RT_MANIFEST`, and Linux `.desktop`.
  - **`--icon=<path.ico>`** (`icon = "..."`): reads native Windows `.ico` files (single/multi-image, selecting the largest entry) directly into `RT_ICON`/`RT_GROUP_ICON` without `rc.exe`; returns `error[CZ076]` if the file is not found.
- Adds automated `v7.2` checks in `tests/verify_release.ps1` for `all_std` (44 modules together), `warn[CZ105]`, `--no-rsrc` (`2,048 B`), and custom `VS_VERSIONINFO` metadata/icon + `cz.toml`.

### Disk Hygiene
- Pruned old release archives & build folders in `dist/` (keeping only the latest `v7.2.0` release, saving ~120 MB).

## [7.1.0] - 2026-12-30

**Cz-lang v7.1.0 — Default App Icon, Manifest & Version Info (Windows `.rsrc` + Linux `_NET_WM_ICON` / `.desktop` / `.svg`)** release: every app compiled with `--direct` now automatically embeds application identity, a modern manifest, and the default **Cz-lang** sapphire-blue `"CZ"` icon without external tools (`rc.exe`).

### Automatic Windows PE `.rsrc` ([`src/backend/direct_rsrc.{h,c}`](src/backend/direct_rsrc.h))
- Wired into all three PE emitters: `direct_pe64.c` (`win-x64`), `direct_pe32.c` (`win-x86`), and `direct_pe_arm64.c` (`win-arm64`).
- **`RT_ICON` (3) + `RT_GROUP_ICON` (14)**: 32×32 32-bpp ARGB rounded-badge icon with `#2563EB → #0F172A` gradient and crisp white `"CZ"` glyph.
- **`RT_VERSION` (16)**: `VS_VERSIONINFO` (`CompanyName=Cz-lang`, `ProductName`/`FileDescription` automatically derived from `window(title: ...)` or source filename stem, `FileVersion=7.1.0.0`, `Comments`).
- **`RT_MANIFEST` (24)**: `requestedExecutionLevel=asInvoker`, Common Controls v6, `dpiAware=true/PM` + `dpiAwareness=PerMonitorV2`, and Windows 7–11 OS compatibility (safely XML-escaped for titles containing `&`, `<`, `>`, `"`).

### Linux X11 `_NET_WM_ICON` & Freedesktop Metadata
- **`_NET_WM_ICON` (`CARDINAL` 32×32 ARGB)**: sent via `XChangeProperty` in all three Cairo emitters (`linux-x64`, `linux-x86`, `linux-arm64`) using the same `cz_icon_fill_argb32()` pixel generator as Windows.
- **Automatic Freedesktop metadata** ([`src/driver/build.c`](src/driver/build.c)): every Linux GUI build (`ir.ui_doc != NULL`) automatically generates `<out>.desktop` and `<out>.svg` alongside the ELF binary for Linux desktop launchers/panels.

## [7.0.0] - 2026-12-30

**Cz-lang v7.0.0 — Scroll, Native OS Dialogs (`std/dialog.cz`), PE `--direct` `Tab` Focus, ELF32 DWARF v4 `.debug_line`, Real `notes_app` Dogfood & Bundled VS Code Extension** release: completes all local items in the `v6.4 → v7.0` roadmap.

### `v6.4.0` — Mature Desktop UI (`pal/win/cz_ui_win.c`, `std/dialog.cz`, `direct_pe64.c`, `direct_pe32.c`)
- **Scroll & Scrollbar** in `pal/win/cz_ui_win.c`: `WM_MOUSEWHEEL` + auto-scroll on `Up`/`Down` arrow navigation and a visual scrollbar thumb for `list` and `textarea`.
- **[`std/dialog.cz`](std/dialog.cz)** (43 → **44 embedded modules**): `dlg_msgbox`, `dlg_info`, `dlg_confirm`, `dlg_open_file`, `dlg_save_file` using Win32 UTF-16 `MessageBoxW` + `comdlg32.dll` (`GetOpenFileNameW`/`GetSaveFileNameW`, verified `OPENFILENAMEW` layout `152B` 64-bit / `88B` 32-bit), with clean stdout fallback on Linux.
- **`VK_TAB` parity in `--direct` Win32/Win64** (`direct_pe64.c`, `direct_pe32.c`): focus cycling across `input`/`textarea`/`list` and ignoring the `\t` control character in `WM_CHAR`.

### `v6.5.0` — Full DWARF v4 `.debug_line` Across All ELFs (`direct_elf_x86.c`)
- Adds `.debug_abbrev`, `.debug_info`, and `.debug_line` sections (DWARF v4 32-bit addr) on `linux-x86` so that **all 3 Linux targets (`x64`, `x86`, `arm64`)** now have valid source line mappings in `readelf --debug-dump=decodedline` & GDB.

### `v6.6.0` — Real Dogfooding App ([`examples/notes_app/`](examples/notes_app/))
- `main.czi` + `main.cz` + `test_cli.cz`: **Cz Notes & Inventory** application built on `std.result`, `std.vec`, `std.map`, `std.strbuf`, `std.dialog`, and `std.fs` (store/search/delete SKUs, action history, file export, integer input validation).
- **Real bug #1 (dogfooding `notes_app`)**: `std/result.cz` previously defined duplicate `struct Result<T, E>` and `struct Option<T>` that shadowed the built-in types (`Ok`/`Err`/`Some`/`None`); removed them (keeping `ResultI64`, `OptionI64`, `ResultPtr`).
- **Real bug #2 (GUI launch test for `notes_app`)**: having `fn main() -> i32 { return 0 }` in a GUI app file caused `_start` in `--direct` (`direct_pe64.c`/`direct_pe32.c`/`direct_elf_*.c`) to call `main()` and exit immediately (`exit_code=0`) without ever invoking `cz_ui_run()`. Removed `fn main()` from `examples/notes_app/main.cz` (matching the `examples/ui_form/main.cz` convention) and tightened `verify_release.ps1` to confirm the `Cz Notes & Inventory (v7.0)` window stays alive and renders across all five native targets (`win-x64`, `win-x86`, `linux-x64`, `linux-x86`, `linux-arm64`).

### `v7.0.0` — Unified Distribution
- Bundled the VS Code extension (`editors/vscode/`) directly into the Windows & Linux release archives (`package_release.ps1`, `package_linux.ps1`).
- Aligned version `7.0.0` across `src/main.c`, `src/driver/lsp.c`, `editors/vscode/package.json`, `README.md`, and `docs/GUIDE.md`.

### External Limitation Notes (Unchanged)
- Features requiring large-scale integration or external hardware outside the local machine remain in future roadmaps: live `win-arm64` execution, `table`/grid widget & full `async` event-loop scheduler, URL/git-registry-based `cz pkg`, macOS target (Mach-O), native Windows CodeView/PDB, Windows 7 VM / physical 32-bit x86 hardware / physical USB-IoT devices, and `git push` (no remote configured yet).

## [6.3.0] - 2026-12-30

**Cz-lang v6.3.0 — Desktop Keyboard Navigation, Clipboard & Linux Cairo `Tab` Focus** release: improves everyday keyboard ergonomics on Windows (`cz_ui_win.c`, `cz preview`) and Linux Cairo (`x64`/`x86`/`arm64`).

### Windows Native UI & Live Preview (`pal/win/cz_ui_win.c`, `src/driver/preview.c`)
- **`Tab` / `Shift+Tab` focus traversal** across all interactive controls (`button`, `input`, `checkbox`, `slider`, `textarea`, `tab`, `list`) with a **2px accent-color GDI+ focus ring** on the focused control.
- **Keyboard activation**: `Enter`/`Space` presses `button` or toggles `checkbox`, `Left`/`Right` adjusts `slider` (`±5%`) or switches `tab`, and `Up`/`Down` selects `list` items.
- **Zero-CRT clipboard & field clear**: `Ctrl+C` (copy UTF-8→UTF-16), `Ctrl+X` (cut), `Ctrl+V` (paste UTF-16→UTF-8, newlines automatically stripped in single-line `input`), and `Ctrl+Backspace` to clear input/textarea.

### Linux Cairo Anti-Aliased UI (`direct_elf_{x64,x86,arm64}_cairo.c`)
- Moved `XLookupString` before the `focus < 0` check and added **`Tab` (`XK_Tab = 0xFF09`) focus cycling** across all `input`/`textarea`/`list` controls (wrap-around + accent border repaint) on `linux-x64`, `linux-x86`, and `linux-arm64`.
- Verified live on WSLg `X0` by injecting `KeyPress` `XK_Tab` into `ui_form` (accent border moved to `input` and anti-aliased redraw occurred across all three architectures `x64`, `x86`, `arm64`).

## [6.2.0] - 2026-12-30

**Cz-lang v6.2.0 — Core Collections (`std/result`, `std/vec`, `std/map`), Real VS Code LSP Client & Developer Guide** release: strengthens everyday ergonomics so Cz-lang is ready for real application development.

### Core Standard Library (`std/*.cz` — 40 → 43 Modules, Embedded)
- **[`std/result.cz`](std/result.cz)**: `Result<T, E>`, `Option<T>`, plus zero-allocation concrete types/helpers (`ResultI64`, `OptionI64`, `ResultPtr`, `res_ok_*`, `res_err_*`, `res_unwrap_or_*`, `opt_some_i64`, `opt_none_i64`, `opt_unwrap_or_i64`).
- **[`std/vec.cz`](std/vec.cz)**: caller/arena-backed `VecI64` & `VecU8` with explicit bounds checks (`init`, `clear`, `is_empty`, `is_full`, `push`, `pop`, `get`, `get_or`, `set`, `swap_remove`, `contains`, `push_bytes`).
- **[`std/map.cz`](std/map.cz)**: open-addressing hash maps `MapU64` & `MapStr` with FNV-1a + linear probing + tombstones (`init`, `clear`, `set`, `get`, `get_or`, `has`, `del`).
- Regenerated `src/driver/embedded_std.h` so all three modules are built into the single `cz.exe` binary (and remain tree-shaken when unused).

### Zero-`npm`-Dependency VS Code LSP Extension (`editors/vscode/`)
- Upgraded [`editors/vscode/extension.js`](editors/vscode/extension.js) from a stub into a full stdio JSON-RPC client for `cz lsp` (real-time diagnostics, completion, hover, definition, rename, documentSymbol, and automatic `initialize`/`didOpen`/`didChange`/`didSave`/`shutdown` lifecycle).
- Updated [`editors/vscode/package.json`](editors/vscode/package.json) to `6.2.0` with the `cz.compilerPath` setting and `cz.buildFile`, `cz.fmtFile`, and `cz.restartLsp` commands.
- Aligned `serverInfo.version` in `src/driver/lsp.c` to `6.2.0`.

### Documentation
- Added a comprehensive practical guide in [`docs/GUIDE.md`](docs/GUIDE.md) (quickstart, language essentials, `defer` + `std.result`/`vec`/`map` examples, `*.czi` wire/cairo/auto UI, 43-module `std/` map, compile target matrix, and tooling/editors).

### Verification & Limitations
- Added E2E tests in `tests/verify_release.ps1` for `std.result`/`std.vec`/`std.map` + `defer` (LIFO, early return, `break`/`continue`) across `win-x64`, `win-x86`, `linux-x64`, `linux-x86`, and `linux-arm64`, plus `Content-Length` stdio JSON-RPC checks against `cz lsp` and `node --check editors/vscode/extension.js`.
- Full DWARF/CodeView debugger support, advanced UI widgets (scroll/clipboard/file dialog/table/HiDPI), macOS, online package registry, and physical hardware validation remain for subsequent phases.

## [6.1.0] - 2026-12-30

**Cz-lang v6.1.0 — Full Linux Cairo Anti-Alias UI Parity (`linux-x64` / `linux-x86` / `linux-arm64`)** release: completes `--ui=cairo` and `--ui=auto` support across all native Linux targets with live pixel verification on WSLg `X0`, while keeping default `--ui=wire` zero-dependency (`phnum=3`).

### Cross-Architecture Cairo + X11 Emitter (`src/backend/direct_cairo_int.h`, `direct_elf_x86_cairo.c`, `direct_elf_arm64_cairo.c`)
- Unified `enum CaSym` and `enum CaDbl` definitions in `src/backend/direct_cairo_int.h` shared across `direct_elf_x64_cairo.c`, `direct_elf_x86_cairo.c`, and `direct_elf_arm64_cairo.c`.
- **`linux-x86` (IA-32 cdecl + x87 FPU, 16B stack alignment)**: upgraded dynamic ELF32 phdrs (`5 → 7` with `PT_PHDR` + `PT_LOAD`), added `dlopen`/`dlsym` stubs, and fixed a stack-frame overlap in `emit_ca32_round_rect` (shifted `double` locals `bx..r` from `[ebp-16..-48]` to `[ebp-24..-56]` so they no longer clobber saved `edi` at `[ebp-12]`).
- **`linux-arm64` (AAPCS64)**: added a full dynamic Cairo+X11 emitter via `dlopen`/`dlsym` and removed the `error[CZ055]` rejection for `linux-x86` & `linux-arm64` in `src/driver/build.c`.
- **Live WSLg `X0` verification (all widgets + anti-aliased text visually inspected, `--ui=wire` remains `phnum=3`)**:
  - `linux-x64`: `ui_form` (`21,792 B`, **709 colors**, `wire` `17,504 B` `phnum=3`), `net_diag` (`31,360 B`, **1,406 colors**), `sci_calc` (`99,320 B`, **969 colors**).
  - `linux-x86` (`qemu-i386` + `libcairo2:i386`): `ui_form` cairo/auto (`21,124 B`, **703 colors**, `wire` `16,932 B` `phnum=3`), `net_diag` (`30,068 B`, **1,392 colors**), `sci_calc` (`82,324 B`, **965 colors**).
  - `linux-arm64` (`qemu-aarch64` + `libcairo2:arm64`): `ui_form` cairo/auto (`21,792 B`, **709 colors**, `wire` `17,504 B` `phnum=3`), `net_diag` (`35,456 B`, **1,406 colors**), `sci_calc` (`99,288 B`, **969 colors**).
- Tightened the Cairo assertion in `tests/verify_release.ps1` to `> 500` unique colors across all 3 architectures (`native`, `qemu-i386`, `qemu-aarch64`) covering both `cairo` & `auto` modes.

### Limitations Outside Local Environment
- Live execution of `win-arm64` binaries, Windows 7 VM / physical 32-bit x86 hardware / physical USB-IoT devices, public mainnet RPC endpoints, and `git push` (no remote configured yet) remain outside the local environment.

## [6.0.0] - 2026-12-30

**Cz-lang v6.0.0 — Direct Linux Cairo Anti-Alias UI (`v5.4.0`), `win-arm64` PE64 Emitter & Cross-Module Generics (`Box<T>`/`Pair<A,B>`)/Traits/Async** release: completes the entire `v5.3.0 → v6.0.0` roadmap wave.

### Linux Direct Cairo Anti-Aliased UI (`v5.4.0`, `src/backend/direct_elf_x64_cairo.c`, `src/driver/build.{h,c}`)
- Adds CLI flag **`--ui=wire|cairo|auto`** (default remains `wire`, 100% zero-dependency `phnum=3`).
- `cairo` & `auto` modes dynamically load `libX11.so.6` + `libcairo.so.2` at runtime via `dlopen`/`dlsym` (`libc.so.6`) using the exact same color/radius tokens from `ui_theme.h` as Windows GDI+ — rendering anti-aliased rounded rects, `Sans` text, round checkmarks, circular slider knobs, progress bars, active tab/list highlights, and seamless `auto` fallback to X11 wire.
- Verified live on **WSLg `X0`** (pixel capture & visual inspection):
  - `ui_form`: `wire` (`17,504 B`, 7 colors) vs `cairo`/`auto` (`21,792 B`, **709 colors**, `nonbg=24,590`)
  - `net_diag` (`--ui=cairo`): `31,360 B`, **1,406 colors**, `nonbg=116,773`
  - `sci_calc` (`--ui=cairo`): `99,320 B`, **969 colors**, `nonbg=182,632`
- Explicitly rejects `--ui=cairo` with `error[CZ055]` on `linux-x86`/`linux-arm64` (because `i386` libs / `arm64` Cairo sysroot are not available locally).

### `win-arm64` PE64 Emitter (`src/backend/direct_pe_arm64.c`, `src/backend/direct_a64_int.h`)
- Shares the AArch64 IR emitter (`a64_emit_ir_funcs` + `a64_emit_fmt_stubs`) with `direct_elf_arm64.c` (Windows-reserved register `x18` is never used).
- Produces pure PE32+ AArch64 binaries (`Machine=0xAA64`, `Magic=0x020B`, `ImageBase=0x140000000`, `DllCharacteristics=0x0160` PC-relative `ADRP+ADD`/`BL`, plus IAT tree-shaking): `hello.cz` = **`2,560 B`** (`kernel32.dll`), `crypto_barcode_demo.cz` = **`607,232 B`** (`kernel32.dll`, `bcrypt.dll`).
- GUI `*.czi` on `win-arm64` is cleanly rejected with `error[CZ055]` until a physical Windows ARM64 host is available for GDI+ verification.

### Cross-Module Type System & Lowering (`src/frontend/ast.h`, `parser.c`, `parser_expr.c`, `lower_v2.c`)
- Adds full support for **generic structs** (`struct Box<T>`, `struct Pair<A, B>`, `Box<i64> { ... }`, `fn wrap<T>(v: T) -> Box<T>`) and **qualified generic calls** (`mod.pick<i64>(a, b)`).
- Adds golden test [`tests/golden/05_generic_struct.cz`](tests/golden/05_generic_struct.cz) and a cross-module `Box<T>` + `mod.pick<i64>` + `trait`/`impl` + `async`/`await` test in `tests/verify_release.ps1` (`V60_XMOD:42,42,42`).

### Limitations Outside Local Environment
- Live execution of `win-arm64` binaries (headers/IAT validated only), 32-bit `i386` / `arm64` `libX11`/`libcairo`, Windows 7 VM / physical 32-bit x86 hardware / physical USB-IoT devices, public mainnet RPC endpoints, and `git push` (no remote configured yet) remain outside the local environment.

## [5.6.0] - 2026-12-30

**Cz-lang v5.6.0 — `cz fmt`, LSP v2 (`hover`/`definition`/`rename`), PE32 `--aslr` `.reloc` & Debug Symbols (`PE32 .cz.map` / `ELF32 .symtab`)** release: completes both the DX/Tooling (`v5.5.0`) and Enterprise Hardening/Debug (`v5.6.0`) waves in full.

### Tooling & Developer Productivity
- **`cz fmt [file.cz|file.czi|dir] [--check]` (`src/driver/fmt.{h,c}`)**: deterministic, idempotent formatter for `*.cz` & `*.czi` (CRLF→LF, trailing whitespace trimming, 4-space indentation based on `{}` depth outside strings/chars/comments, collapsing excess blank lines, and a single trailing newline).
- **LSP v2 (`src/driver/lsp.c`, `cz-lsp 5.5.0`)**: implements `textDocument/hover` (markdown declaration signatures), `textDocument/definition` (search across open documents), and `textDocument/rename` (ignoring comments & string literals). `cz lsp --self-test` now checks all 6 capabilities (`LSP_OK:caps=6,diags=ok,syms=ok,completion=ok,hover=ok,definition=ok,rename=ok`).

### x86 Enterprise Hardening & Debug Info
- **Opt-in PE32 ASLR (`--aslr`, `src/backend/direct_pe32.c`, `src/driver/build.{h,c}`)**: builds a `.reloc` section (`IMAGE_REL_BASED_HIGHLOW`), enables `DYNAMIC_BASE | NX_COMPAT` (`0x0140`), and keeps default PE32 fixed-base ultra-compact. (`direct_pe64.c` is already fully RIP-relative with `HIGH_ENTROPY_VA | DYNAMIC_BASE | NX_COMPAT = 0x0160`.)
- **Debug Maps & Symbols**:
  - **`PE32 .cz.map`** (`src/backend/direct_pe32.c` + `LineList` in `src/backend/direct_x86.c`): records `FN` and `LINE` entries to `<out>.cz.map` for `win-x86` crash address mapping.
  - **`ELF32 .symtab`/`.strtab`/`.shstrtab`** (`src/backend/direct_elf_x86.c`): verified via `readelf -S -s` (5 section headers, all global functions `print`/`println`/`main` indexed).

### Remaining Roadmap (`v5.4.0` & `v6.0.0`)
- **`v5.4.0`** (Cairo anti-aliasing on Linux `--direct`) and **`v6.0.0`** (`win-arm64` PE64 + cross-module generic/trait/async monomorphization) are scheduled for the next release per [improvement_roadmap_v5.3_to_v6.0.md].

## [5.3.0] - 2026-12-30

**Cz-lang v5.3.0 — Frontend Modular Split, x86 Register Allocation & Live `win-x86` SChannel TLS/WSS Verification** release: creates maintainability headroom below the `2,200 LOC` CI cap by splitting `sema.c` and `parser.c`, adds 32-bit IA-32 *linear scan register allocation* (`ebx`/`esi`/`edi`), and verifies SChannel TLS/WSS + Host/SNI override + Auto-DNS + EVM ABI live on `win-x86`.

### Modular Frontend Refactor (LOC Headroom)
- **`src/frontend/sema.c` (`2,130 → 1,321 LOC`)**: split into `sema.c` + `sema_expr.c` (`789 LOC`) + `sema_internal.h`.
- **`src/frontend/parser.c` (`2,063 → 1,480 LOC`)**: split into `parser.c` + `parser_expr.c` (`561 LOC`) + `parser_internal.h`.
- All `.c` files in `src/frontend/` are now **`<= 1,480 LOC`** with no behavioral changes.

### 32-bit x86 Register Allocation (`src/backend/regalloc.{h,c}`, `src/backend/direct_x86.c`)
- Adds `regalloc_linear_scan_ex(fn, max_regs, allow_64bit, &ra)` so `<= 4B` scalar slots on IA-32 are allocated to `ebx`/`esi`/`edi` (while `i64`/`u64`/float/aggregates stay on the stack with `push`/`pop` guards around `rep movsb`/`rep stosb`).
- Measured `--opt=1` binary size reductions:
  - `sci_calc_x86.exe`: `75,776 → 63,488 B` (**-16.2%**)
  - `net_diag_x86.exe`: `19,456 → 18,432 B` (**-5.3%**)
  - `sci_calc/test_cli` (`win-x86`): `67,584 → 49,152 B` (`opt=0 → opt=1`, **-27.3%**)
  - `crypto_barcode_demo` (`win-x86` / `linux-x86`): `617,472 → 270,848 B` / `626,780 → 278,528 B` (`opt=0 → opt=1`, **`CRYPTO_BARCODE_ALL_OK`**)

### Live SChannel TLS/WSS Verification on `win-x86` (`tests/verify_release.ps1`)
- Ran the full `v45_suite.cz` suite against a local Python loopback server on the PE32 `win-x86` target: `VHOST:{"jsonrpc": "2.0", "id": 4, "result": "rpc.cz.local"}`, **`V45_OK` (`rc=0`)** — proving 32-bit SChannel handshake/encrypt/decrypt (`ScHandle=8B`, `SCHANNEL_CRED=56B`), `wss://` ping/pong, Host/SNI override, dual-stack Auto-DNS, and EVM ABI decoding work end-to-end.

## [5.2.0] - 2026-12-29

**Cz-lang v5.2.0 — Full `linux-x86` X11 Wire UI & 32-bit Stdlib ABI Parity** release: closes all local `v5.1.0` gaps by adding a pure zero-dependency native X11 UI on `linux-x86` (full parity across 5 native targets: `win-x64`, `win-x86`, `linux-x64`, `linux-x86`, `linux-arm64`), fixing 5 32-bit ABI bugs in `std/` and the `lseek` syscall, and verifying rendered X11 pixels live on WSLg Xwayland (`X0`).

### Native X11 UI for `linux-x86` (`src/backend/direct_elf_x86.c`)
- Replaced the `error[CZ055]` diagnostic with a **pure X11 wire protocol** emitter over `AF_UNIX` `/tmp/.X11-unix/X0` using `int 0x80` syscalls (zero `libX11.so.6` dependency), supporting `label`, `button`, `tab` (with dynamic active accent bar), `input`, `textarea`, `list`, `checkbox`, `progress`, `slider`, `on_load`, `on_timer` (`SYS_poll`), `ButtonRelease`, `KeyPress`, `MIT-MAGIC-COOKIE-1` auth, and compact `ui_texts` unpacking into `.bss`.
- Verified live against the WSLg Xwayland (`X0`) server via `QueryTree` + `GetWindowAttributes` + `GetImage`:
  - `ui_form_x64`: `400×290`, `map_state=2`, **`nonbg=3316`** (`17,504 B`)
  - `ui_form_x86` (`qemu-i386`): `400×290`, `map_state=2`, **`nonbg=3316`** (`16,592 B`, **pixel-for-pixel identical**)
  - `ui_form_arm64` (`qemu-aarch64`): `400×290`, `map_state=2`, **`nonbg=3316`** (`17,504 B`, **pixel-for-pixel identical**)
  - `net_diag_x86` (`qemu-i386`): `580×470`, `map_state=2`, **`nonbg=11687`** (`25,040 B`)
  - `sci_calc_x86` (`qemu-i386`): `580×705`, `map_state=2`, **`nonbg=40726`** (`83,632 B`)

### 32-bit ABI Audit & Fixes (`std/` & `int 0x80`)
- **`std/time.cz`**: changed `LinuxTimespec` to `{ tv_sec: isize, tv_nsec: isize }` (8B on `linux-x86`, 16B on 64-bit) with explicit casts to `i64` before multiplying by `1000`/`1000000`.
- **`std/net.cz`**: changed `NetTimeVal` to `{ tv_sec: isize, tv_usec: isize }` using `sizeof(NetTimeVal)` for `SO_RCVTIMEO`/`SO_SNDTIMEO`, and fixed `DNS_RECORD` offsets in `net_win_dns_lookup` using `sizeof(ptr)` (`wtype @8/16, wlen @10/18, data @24/32`).
- **`std/tls.cz`**: changed `ScHandle` to `{ dwLower: usize, dwUpper: usize }` (8B Win32 / 16B Win64) and `sizeof(ptr)`-based `SCHANNEL_CRED.dwFlags` offsets (`@48` Win32 / `@72` Win64).
- **`src/backend/direct_elf_x86.c`**: fixed the `cz_linux_lseek` stub to skip `off_hi` (`[esp+0x1C]`) so `edx` carries `whence` (`[esp+0x20]`), and preserved `ecx` (`gc_id`) during `rep stosd` in `CreateWindow`/`CreateGC` initialization.

### Limitations Outside Local Environment
- Testing on a Windows 7 VM / physical 32-bit x86 hardware, physical USB/IoT peripherals, public mainnet RPC endpoints, and `git push` (no remote configured yet) remain outside the local environment.

## [5.1.0] - 2026-12-29

**Cz-lang v5.1.0 — Tree-Shaking DCE, BSS UI Buffers, `direct_pe64` GDI+ Fixes, Scientific Calculator & Native 32-bit x86 (`win-x86` PE32 & `linux-x86` ELF32)** release: drastically cuts native binary sizes without GC (deterministic zero-CRT), adds a scientific calculator + unit converter app, and delivers full IA-32/x86 + SSE2 architecture support on Windows and Linux.

### Binary Size Optimization (Zero-CRT Tree-Shaking)
- **Inter-procedural tree-shaking DCE (`ir_shake_unused()` in `src/ir/ir_opt.{h,c}`, `src/driver/build.c`)**:
  - Performs BFS call-graph reachability from `main` and all UI handlers (`on_load`/`on_timer`/widget events), pruning unused functions/globals/externs (preserving `ExitProcess`), deduplicating & pruning string literals via FNV-1a, and recomputing `needs_fmt_rt`. (The `wasm32` target is excluded so exported library functions remain intact.)
- **Conditional `fmt` runtime & `.bss` `ui_texts`**: moves the `ui_texts` buffer from initialized on-disk data into `.bss` with compact NUL-terminated unpacking in `direct_pe64.c`, `direct_elf_x64.c`, and `direct_elf_arm64.c`, and only emits `fmt` stubs when `mod->needs_fmt_rt` is true.
- **Measured size reductions (`win-x64` / Linux ELF64)**:
  - `hello.exe`: `2,560 → 2,048 B` (`hello_x86.exe`: `2,048 B`)
  - `net_diag.exe`: `83,456 → 22,016 B` (**-73.6%**); `net_diag_x86.exe`: `19,456 B`
  - `net_diag_x64.elf`: `33,728 → 27,072 B` (**-19.7%**); `net_diag_arm64.elf`: `27,072 B`
  - `sci_calc.exe`: `108,032 → 79,872 B` (**-26.1%**); `sci_calc_x86.exe`: `75,776 B`
  - `ui_counter.exe`: `13,824 → 10,752 B` (`ui_counter_x86.exe`: `8,192 B`)
  - `ui_form.exe`: `13,824 → 10,752 B` (`ui_form_x86.exe`: `8,704 B`)
  - `serial_monitor.exe`: `15,872 → 10,752 B` (`serial_monitor_x86.exe`: `9,216 B`)

### x86 Architecture Support (32-bit IA-32 + SSE2)
- **`src/frontend/sema.c`**: `sizeof(ptr) == sizeof(isize) == sizeof(usize) == 4` for the `x86` target (as well as `wasm32`).
- **`src/backend/direct_x86.c` & `src/backend/direct_x86_int.h`**: shared IA-32 + SSE2 IR emitter (64-bit `div`/`mod`/`shl`/`shr`/`sar` helpers, `fmt` ring buffer, 4 KB stack page probe for large frames such as `mlkem768_keygen` on Windows).
- **`src/backend/direct_pe32.c` (`--target=win-x86`)**: zero-CRT PE32 emitter (`Machine=0x014C`, fixed base `0x00400000`, `SizeOfStackReserve=4MB`), arbitrary Win32 stdcall DLL imports, and **full anti-aliased GDI+ UI** (visually tested on 6 samples including `sci_calc_x86.exe` & `net_diag_x86.exe`).
- **`src/backend/direct_elf_x86.c` (`--target=linux-x86`)**: zero-libc ELF32 emitter (`EM_386`, base `0x08048000`), 22 `int 0x80` syscall stubs, dynamic `.so` linking (`PT_INTERP /lib/ld-linux.so.2`, `PT_DYNAMIC/DT_REL`). Tested under `qemu-i386`: `hello`, `sci_calc/test_cli`, and `crypto_barcode_demo` (**`CRYPTO_BARCODE_ALL_OK`** incl. X25519, BIP-340, ML-KEM-768, AES-256-GCM, 1D/2D barcodes).

### Bug Fixes & New Reference App
- **`src/ir/ir_gen.c` (`IR_LOAD` deref `*ptr`)**: fixed `ins->src_type` on the `*ptr` dereference operator from pointer type to pointee type (`e->resolved_type`) so aggregate/scalar loads via `*ptr` on 32-bit backends (`x86` & `wasm32`) do not read 4 bytes of pointer address.
- **`src/backend/direct_x86.c`**: moved `IR_ITOF`/`IR_FTOI` scratch slots to `[ebp-32..-13]` so they do not clobber saved `ebx/esi/edi`; fixed `IR_UI_GET_VALUE` to store the full 64-bit value (`edx:eax` with `cdq` in `direct_pe32.c`).
- **`src/backend/direct_pe32.c`**: fixed `ebx` register clobber in `p32_emit_tab_labels` that caused windows with `tab` controls (`net_diag_x86`, `sci_calc_x86`) to fail `WM_PAINT`.
- **`src/backend/direct_pe64.c`**: fixed 4 GDI+ rendering bugs (`pe_draw_text` `r15` clobber + local overlap, `pe_round_rect` `xmm4/5` clobber & `radius <= 0`, `hit_done_jmps[64→256]` capacity, and `tab` label splitting).
- **`examples/sci_calc/`**: scientific calculator + 6-category unit converter app (`Panjang`, `Massa`, `Suhu`, `Data`, `Sudut`, `Kecepatan`) with `test_cli.cz` tested across all 5 native targets (`win-x64`, `win-x86`, `linux-x64`, `linux-x86`, `linux-arm64`).

### Current Scope & Out-of-Environment Limitations
- Direct X11 UI for `linux-x86` is not yet implemented (`direct_elf_x86.c` emits an explicit `error[CZ055]` diagnostic); native GDI+ UI for `win-x86` is already fully active.
- Windows 7 VM / physical 32-bit x86 hardware testing, physical USB/IoT peripherals, public mainnet RPC, and Git remotes remain outside the local environment.

## [5.0.0] - 2026-12-29

**Cz-lang v5.0.0 — Audit & Perfection** release: closes all `v4.3`–`v4.6` audit findings with bit-exact NIST/FIPS/ISO verification, pure Cz-lang 1D/2D decoders, 2 fixes for 2D spec bugs, and native 32-bit pointer/slice ABI on `wasm32`.

### Audit & Critical Bug Fixes
- **`std/matrix2d.cz` (QR Code, ISO/IEC 18004)**: fixed a bug in `qr_draw_format` where bit `i == 8` fell into the `14 - i = 6` branch and overwrote timing pattern column 6 (`RS_syns_zero=True` verified against an independent Python verifier).
- **`std/matrix2d.cz` (Aztec Code Compact, ISO/IEC 24778)**: fixed data-layer geometry that previously overlapped the mode ring (`d = 5 + li*2 + 1` → `d = 7 + li*2`), non-overlapping arm length (`side - 2` → `arm = 2*d - 1`, L1 capacity `104 >= 102` bits), bit-stuffing conditions (`(w >> 1) == 0` / `(mask >> 1)`), and added the 11-bit extended Byte Shift length (`len = 32..55`) so **Layer 4 (`27×27`)** is fully active.
- **`std/matrix2d.cz` & `std/barcode.cz` (Pure Cz-lang Decoders)**: added Reed-Solomon-verified decoders `qr_decode_m` (V1–V6 multi-block), `datamatrix_decode` (10×10–24×24), `aztec_compact_decode` (L1–L4), `barcode_decode_code128b`, and `barcode_decode_ean13`.
- **Native `wasm32` 32-bit pointer/slice ABI & auto-sized memory (`src/frontend/sema.h`, `src/frontend/sema.c`, `src/ir/ir_gen.c`, `src/backend/direct_wasm32.c`, `src/driver/build.c`)**:
  - `sema` now understands `target_arch = "wasm32"` (`sizeof(ptr) == sizeof(isize) == sizeof(usize) == 4`, `sizeof(str) == sizeof([]T) == 8`, 4B alignment); `ir_gen` uses `ty_ptr->size` for the `str.len` field offset; `direct_wasm32` maps `TY_ISIZE`/`TY_USIZE` to `i32` and auto-computes linear memory page count (minimum 4 pages + ≥ 256 KiB stack/heap headroom).
  - [wasm_wasi.cz](examples/wasm_wasi.cz) now uses a native `buf: ptr` field without the `u32` workaround.

### Independent Standards Verification (Bit-Exact)
- **ML-KEM-768 (`std/pqc.cz`, FIPS 203)** matches an independent FIPS 203 Python reference bit-for-bit (`d=0x11×32, z=0x22×32, m=0x33×32`):
  - `EK_SHA256`: `27ee97675ef5c87eab6f25d7348c278ff46ed744eb5ffd7076edc87a00bffa3b`
  - `DK_SHA256`: `6b2f3d247111e62631c012de65d05090011c7ff3830752cb00bea35ab5b976c2`
  - `CT_SHA256`: `880a7378ab0824e20ea40f5dc9bb4c75e5c7ab4735facbf9c963688f279899be`
  - `SS_HEX   `: `dea5fdd2340a17c7507d1fe5c0609bcba4190e08007d5f7f98c8fecab10bc8fa`
- **AES-256-GCM (`std/aead.cz`, NIST SP 800-38D)**: passes TC13 (`tag=530f8afbc74536b9a963b4f1c4cb738b`) and TC14 (`ct=cea7403d4d606b6e074ec5d3baf39d18`, `tag=d0d1c8a799996bf0265b98b5d48ab919`).
- **ISO/IEC 18004 / 16022 / 24778**: zero Reed-Solomon syndrome (`RS_syns_zero=True`) verified by an independent Python script, and pure Cz-lang encode→decode roundtrips pass for QR V1–V6 (`21×21..41×41`), Data Matrix (`10×10..24×24`), Aztec Compact (`L1..L4`, `15×15..27×27`), Code 128B, and EAN-13 on `win-x64`, `linux-x64`, and `linux-arm64` QEMU.

### Limitations Outside Local Environment
- Physical Windows 7 VM testing, FIPS 140-3 HSM hardware *side-channel* audits, physical USB printers/scanners, public mainnet RPC endpoints, on-chain deployment (Stylus/CosmWasm), and physical *hardware wallets* are outside local testing scope.

## [4.6.0] - 2026-12-29

**Cz-lang v4.6.0 — Modern Cryptography, Post-Quantum ML-KEM-768 (FIPS 203), 1D/2D Barcodes & Dot-Matrix/Label Printer Languages** release: expands stdlib to **40 embedded modules** (`2,318,900+ B`) in pure zero-CRT Cz-lang.

### Modern & Post-Quantum Cryptography (`std/`)
- **`std/csprng.cz`**: cross-platform native OS CSPRNG (`bcrypt.dll::BCryptGenRandom` Win7–11 & `/dev/urandom` Linux).
- **`std/crypto.cz`**: adds `ct_eq` (constant-time compare), `shake128_hash`/`shake256_hash` (FIPS 202 XOF), `hkdf_sha256`/`hkdf_sha512` (RFC 5869), `blake2b_hash`/`blake2s_hash` (RFC 7693), `blake3_hash` (multi-chunk Merkle tree), `pbkdf2_hmac_sha256`, and `scrypt_derive` (RFC 7914).
- **`std/aead.cz`**: `chacha20_block`/`hchacha20`/`chacha20_xor`, `poly1305_mac` (RFC 8439 radix 2^26), `chacha20_poly1305_encrypt`/`decrypt`, `xchacha20_poly1305_encrypt`/`decrypt`, plus `aes256_encrypt_block` (FIPS 197) + `ghash` + `aes256_gcm_encrypt`/`decrypt` (NIST SP 800-38D).
- **`std/x25519.cz`**: `x25519_scalarmult`/`x25519_pubkey` (RFC 7748 Montgomery ladder with `cswap`) and **`bip340_schnorr_sign`/`verify`** (Bitcoin Taproot).
- **`std/pqc.cz`**: complete **ML-KEM-768 (FIPS 203 / Kyber-768)** (`sha3_512_hash`, NTT/INTT `q=3329`, `mlkem768_keygen`, `mlkem768_encaps`, `mlkem768_decaps` with constant-time `ct_eq` *implicit rejection*).

### 1D Barcodes, 2D Matrices & Printer Languages (`std/`)
- **`std/barcode.cz`**: pure 1D bitmap + SVG generators (`barcode_code128b`, `barcode_code39`, `barcode_ean13`, `barcode_upca`, `barcode_ean8`, `barcode_itf14`, `barcode_codabar`, `barcode1d_to_svg`).
- **`std/matrix2d.cz`**: pure 2D generators with generic `GF(2^m)` Reed-Solomon (`rs_compute_ecc`), SVG & ESC/POS `GS v 0` raster export (`matrix2d_to_svg`, `matrix2d_to_escpos_raster`):
  - **QR Code** (ISO/IEC 18004, V1–V6, Byte mode, ECC Level M, auto-mask penalty)
  - **Data Matrix ECC 200** (ISO/IEC 16022, 10×10–24×24, ASCII encodation, `GF(256)` poly `0x12D`, Annex F Utah placement)
  - **Aztec Code Compact** (ISO/IEC 24778, Layers 1–4, mode message RS `GF(16)`)
- **`std/printer.cz`**: adds **Epson ESC/P** dot-matrix (`escp_init`, `escp_bold`, `escp_condensed`, `escp_cpi`, `escp_text_line`, `escp_form_feed`, `escp_bit_image_8pin`), **Zebra ZPL II** (`zpl_start`/`end`/`text`/`code128`/`qr`/`datamatrix`/`aztec`), and **TSC TSPL** (`tspl_begin`/`barcode`/`qr`/`dmatrix`/`print`).
- **New example**: [crypto_barcode_demo.cz](examples/crypto_barcode_demo.cz) (verified identical across `win-x64`, `linux-x64`, and `linux-arm64` QEMU).

### Honest Notes / Limitations
- Cryptographic vectors were verified against FIPS 202/197, RFC 5869/7693/7748/7914/8439, BIP-340 (`e907831f...`), and BLAKE3 (`6437b3ac...`); ML-KEM-768 passes full `KeyGen -> Encaps -> Decaps` + *implicit rejection* (not yet compared bit-for-bit against external NIST KAT `.rsp` files).
- 2D generators (`qr_encode_m`, `datamatrix_encode`, `aztec_compact_encode`) emit valid structured matrices & raster/SVG (not yet verified with external camera/zbarimg decoders since those tools are not installed in the test environment).
- Cryptographic implementations are written in pure functional Cz-lang without hardware/assembly side-channel audits (not a replacement for a FIPS 140-3 validated HSM).

## [4.5.0] - 2026-12-29

**Cz-lang v4.5.0 — Windows SChannel TLS/WSS (Win7–11), Auto-DNS Dual-Stack, EVM ABI Decoder & WASM Host Imports / Floats** release: closes all functional limitations of `v4.3.0` and `v4.4.0` with zero-CRT native implementations.

### Key Changes
- **Native Windows SChannel TLS (`std/tls.cz`, `secur32.dll`)**:
  - Adds `ScTlsConn` and functions `tls_sc_open_sock`/`ipv4`/`ipv6`/`host`, `tls_sc_write`, `tls_sc_read`, `tls_sc_close`, plus `tls_sc_get_body_*`/`tls_sc_post_json_*` built on `AcquireCredentialsHandleW`, `InitializeSecurityContextW`, `QueryContextAttributesW`, `EncryptMessage`, `DecryptMessage`, and `HeapAlloc`/`HeapFree` (zero-leak, verified Win64 ABI: `SCHANNEL_CRED=80B`, `SecBuffer=16B`, `SecPkgContext_StreamSizes=20B`).
  - Routes Windows `tls_get_body_ipv4_ex`, `tls_post_json_ipv4_ex`, `tls_get_body_ipv6_ex`, and `tls_post_json_ipv6_ex` through SChannel for **explicit Host & SNI overrides** and **Windows 7 SP1 – Windows 11** compatibility.
- **WebSocket `wss://` SChannel + Ping/Pong & Auto-DNS (`std/ws.cz`)**:
  - Windows `wss://` switches from WinHTTP WebSocket (Win8+) to raw RFC 6455 over **SChannel (`mode = 3`)** — now works on **Windows 7 SP1 – Windows 11**, supports `Host`/`SNI` overrides, and **`ws_conn_send_ping` is active across all OSes & modes**.
  - `ws_open_url("ws://..." | "wss://...")` and `wss_open_host` now auto-resolve hostnames (IPv4/IPv6 dual-stack) on **both Linux and Windows**.
- **Cross-OS Auto-DNS Resolver (`std/net.cz`)**:
  - Linux reads the first nameserver (IPv4/IPv6) from `/etc/resolv.conf` (`net_parse_first_nameserver`, `net_linux_get_nameserver`) with `1.1.1.1` fallback; Windows uses `dnsapi.dll::DnsQuery_A` (`A` & `AAAA`, `DnsFree`).
  - Adds `net_resolve_host_ipv4_or_v6`, `net_resolve_host_ip`, and `net_tcp_connect_host`.
- **EVM ABI Decoder & URL JSON-RPC (`std/web3.cz`)**:
  - Adds `abi_decode_u256`, `abi_decode_u64` (upper 192-bit overflow check), `abi_decode_bool`, `abi_decode_address` (upper 12B check), `abi_encode_bytes_dyn`, `abi_decode_bytes_dyn`, `abi_encode_u256_array_dyn`, `abi_decode_u256_array_dyn`.
  - Adds `rpc_call_url_json("http://..." | "https://...", method, params_json, id, out, cap, verify_cert)` with IPv4/IPv6 auto-DNS and SChannel Host/SNI on Windows.
- **Direct WebAssembly Host Imports (WASI) & Float Ops (`src/backend/direct_wasm32.c`, `examples/wasm_wasi.cz`)**:
  - Emits the **Import Section (`id=2`)** with *reachability DCE* (only `extern` symbols actually called via `IR_EXTERN_CALL`, so the default `kernel32.dll::ExitProcess` does not leak into `.wasm`).
  - Supports `extern "env"` / `extern "wasi_snapshot_preview1"` and all `f32`/`f64` float ops (`IR_FADD`/`FSUB`/`FMUL`/`FDIV`/`FNEG`, `IR_FCMP_*`, `IR_ITOF`/`FTOI`/`FCAST`, and float return fallback).
  - New example [wasm_wasi.cz](examples/wasm_wasi.cz) tested under Node.js (`rc=0`, `fee=215`, `logs=1025`, `stdout="WASI_OK\n"`).

### Honest Notes / Limitations
- Network tests (`v4.3`–`v4.5`) run against local loopback servers (`127.0.0.1`/`::1`/`localhost`), not public mainnet endpoints or physical Windows 7 VMs (though all symbols used from `secur32.dll`/`dnsapi.dll`/`ws2_32.dll` are Windows 7 SP1+ OS APIs).
- Pointer structs on `wasm32` still use 64-bit `sema` field sizing; for the WASI `ciovec` ABI use `{ buf: u32, len: u32 }`. Automated on-chain deployment (Stylus/CosmWasm) and physical hardware wallet drivers are outside stdlib scope.

## [4.4.0] - 2026-12-29

**Cz-lang v4.4.0 — Full IPv6 (`AF_INET6`), DNS `AAAA`, `ws://`/`wss://` URL Client & Dual-Stack Parity** release: completes the zero-CRT networking & Web3 stack with full IPv6 support, encrypted WebSockets (`wss://`) across Windows & Linux, and `MSG_NOSIGNAL` fixes for Linux TCP `send`.

### Key Changes
- **`std/net.cz`**:
  - Adds `SockAddrIn6` (28B), OS-specific `AF_INET6`/`IPV6_V6ONLY` constants, `net_strip_ipv6_brackets`, **RFC 4291** parser `net_parse_ipv6` (including `::` compression & IPv4-mapped `::ffff:127.0.0.1`), and canonical **RFC 5952** formatter `net_format_ipv6`.
  - Adds IPv6 TCP/UDP sockets (`net_tcp6_open`/`connect`/`listen`/`listen_loopback`, `net_udp6_open`/`sendto`/`recvfrom`, `net_tcp_connect_host_ip`).
  - Adds **DNS `AAAA` (RFC 3596)** resolver over IPv4 & IPv6 (`net_dns_build_query_type`, `net_dns_parse_rr_checked`, `net_dns_parse_aaaa_checked`, `net_dns_resolve_aaaa_via`, `net_dns_resolve_aaaa_v6`).
  - Fixes Linux `net_tcp_send` to use `cz_linux_sendto(..., MSG_NOSIGNAL=0x4000, ...)` so a peer closing the connection does not deliver a fatal `SIGPIPE`.
- **`std/http.cz`**: extracts `http_exchange_on_sock` and adds `http_send_raw_ipv6_timeout`, `http_get_ipv6_timeout`, `http_get_ipv6`, and `http_post_json_ipv6`.
- **`std/tls.cz`**:
  - Windows: adds `tls_win_format_host` (automatically wraps IPv6 literals in `[...]` so `WinHttpConnect` does not reject them with error `12005`), plus `tls_get_body_ipv6_ex` and `tls_post_json_ipv6_ex`.
  - Linux: extracts `tls_ssl_open_fd`/`write`/`read`/`close`/`open_ipv4`/`open_ipv6`/`open_host_ip` and `tls_http_ssl_exchange`, and adds `tls_get_body_ipv6_ex` and `tls_post_json_ipv6_ex`.
- **`std/ws.cz`**:
  - Adds unified `WsConn` supporting **`ws://` and `wss://`**, IPv4 & IPv6, and URL parser `ws_open_url("ws://[host]:port/path" | "wss://[host]:port/path", verify_cert, &conn)` (`wss_open_host`, `wss_open_ipv4`, `wss_open_ipv6`, `ws_open_ipv4`, `ws_open_ipv6`, `ws_conn_send_text`/`binary`/`ping`/`recv`/`close`).
  - Windows `wss://` uses **`winhttp.dll`** WebSocket (`WinHttpWebSocketCompleteUpgrade`, `Send`, `Receive`, `Close`; Win8–11); `ws://` uses raw RFC 6455 (Win7–11). Linux `wss://` uses **`libssl.so.3`** OpenSSL. Legacy wrappers `ws_connect_ipv4`/`ws_send_text`/`ws_recv_frame`/`ws_close` remain fully compatible (plus `ws_connect_ipv6`).
- **`std/web3.cz`**: adds `rpc_call_http_ipv6`, `rpc_call_https_ipv6`, and `ws_rpc_subscribe`.

### Honest Notes / Limitations
- On Windows 7, `WinHttpWebSocket*` is unavailable (requires Windows 8+ for `wss://`); `ws://` still works on Windows 7–11.
- On Linux, `ws_open_url("wss://hostname/...")` currently expects literal IPv4/IPv6 addresses (no built-in auto-DNS inside `ws_open_url` yet; resolve first via `net_dns_resolve_via` / `net_dns_resolve_aaaa_via`).
- `ws_conn_send_ping` under WinHTTP `wss://` mode returns `false` because WinHTTP manages ping/pong automatically.

## [4.3.0] - 2026-12-29

**Cz-lang v4.3.0 — Web3 Standard Library & Direct WebAssembly (`wasm32`) Backend** release: adds **7 pure zero-CRT Web3 modules** (`34` total embedded modules, `1,259,625 B`), extends `std/crypto.cz`, `std/strbuf.cz`, & `std/tls.cz` (`POST JSON`), adds the **`--target=wasm32`** binary emitter directly from IR with no external toolchain, and fixes a `0` number-formatting bug in the `linux-arm64` backend.

### New Modules & Extensions (`std/`, 34 embedded modules)
- **`std/u256.cz`**: 256/512-bit bigint arithmetic (`U256`, `U512`, `u64_mul_wide` without `__int128`, `mod_mul`/`mod_pow`/`mod_inv_prime`, BE & LE encode/decode).
- **`std/encoding.cz`**: `hex_encode`/`hex_encode_0x`/`hex_decode`, `base64_encode`/`decode`, `base58_encode`/`decode`, `base58check_encode`/`decode`, and `bech32_encode_segwit` (BIP-173 & BIP-350).
- **`std/crypto.cz`**: adds `keccak_f1600`, `keccak256_hash`, `sha3_256_hash`, `ripemd160_hash`, `hash160`, `sha512_*`, `hmac_sha512`, `pbkdf2_hmac_sha512_64`, and `sha1_hash`.
- **`std/secp256k1.cz`**: secp256k1 Jacobian elliptic curve (`secp_mul`, `secp_pubkey_from_priv`, compressed/uncompressed encoding, low-S BIP-62 `secp_sign` + `recid`, `secp_verify`, `secp_recover`/`ecrecover`).
- **`std/ed25519.cz`**: Ed25519 RFC 8032 §5.1 (`ed25519_pubkey`, `ed25519_sign`, `ed25519_verify`).
- **`std/wallet.cz`**: `bip39_mnemonic_to_seed` (PBKDF2-HMAC-SHA512 2048 rounds), `bip32_master`/`bip32_derive_child` (hardened & normal), `eth_address_eip55`, `btc_p2pkh_address`, `btc_p2wpkh_address`, and `sol_address_from_seed`.
- **`std/ws.cz`**: **RFC 6455** WebSocket client (`ws_compute_accept`, `ws_connect_ipv4`, masked `ws_send_frame`/`ws_send_text`, `ws_recv_frame`, `ws_close`).
- **`std/web3.cz`**: **RLP** encoder, **EVM ABI** encoder (`abi_selector`, `abi_erc20_transfer`, `abi_erc20_balance_of`), **EIP-1559 Type-2** transaction signer (`eth_sign_eip1559_tx`), `eth_personal_sign_hash` (EIP-191), and HTTP/HTTPS JSON-RPC clients (`eth_rpc_block_number_http`, `sol_rpc_get_slot_http`, `btc_rpc_block_count_http`).
- **`std/tls.cz` & `std/strbuf.cz`**: adds `tls_post_json`, `tls_post_json_ex`, `tls_post_json_ipv4_ex` (Windows WinHTTP & Linux OpenSSL `libssl.so.3`) plus `strbuf_push_bytes`.

### Backend & Bug Fixes
- **Direct WebAssembly Emitter (`src/backend/direct_wasm32.c`, `--target=wasm32`)**: emits standalone `.wasm` modules (`\0asm` v1, exported `memory`, global stack pointer, structured `loop/block/br_table` dispatcher, i32/i64/f32/f64, linear-memory frames for structs/arrays/address-taken scalars & params, persistent global state) without Emscripten/LLVM/wabt. Explicitly rejects direct OS `extern` calls (`CZ055`).
- **Fix `src/backend/direct_elf_arm64.c`**: fixed patching of unconditional branch `sj` (`a64_patch_cb` → `a64_patch_b`) in the `0` integer-formatting helper (`fmt_int`), which previously jumped to the wrong offset for value `0` on ARM64 (caught by `SECP256K1_ECRECOVER_OK:0`).
- **New examples**: `examples/web3_demo.cz` (official vectors across `win-x64`, `linux-x64`, `linux-arm64`) and `examples/wasm_contract.cz`.

## [4.2.0] - 2026-12-29

**Cz-lang v4.2.0 — Native OS Anti-Aliased UI (GDI+ Windows 7–11 & Cairo Linux)** release: unifies all UI renderers (`pal/win/cz_ui_win.c`, `preview`, `design`, `direct_pe64`, `pal/linux/cz_ui_x11.c`, `direct_elf_{x64,arm64}`) under the single design token header `src/common/ui_theme.h`, replacing flat GDI/box drawing with the **GDI+ Flat C API** on Windows 7–11 and **dynamic Cairo + X11 (`dlopen`)** on Linux.

### Key Changes
- **Shared design tokens (`src/common/ui_theme.h`)**: single source of truth for the Slate/Blue palette (`dark` & `light`, input `#0B1120`, accent `#2563EB`), corner radii (`6`/`5`/`4`/`5`/`5`), `CZ_UI_LIST_ROW_H = 22`, and ARGB/COLORREF/RGB macros.
- **Windows GDI+ Flat C API (`pal/win/ui_gdip_win.h`)**: zero-CRT dynamic `gdiplus.dll` loader (no extra `.lib`, native on Windows 7–11), `SetProcessDPIAware()`, `BitBlt` double-buffering, `SmoothingModeAntiAlias`, `TextRenderingHintClearTypeGridFit` `Segoe UI` UTF-16, round-cap checkmarks, and circular slider knobs. Applied to:
  - `pal/win/cz_ui_win.c` (compiled binaries `--asm=nasm/ml64`)
  - `src/driver/preview.c` (`cz preview`)
  - `src/driver/design.c` (`cz design` Win32)
  - `src/backend/direct_pe64.c` (`cz build --direct` GUI, fixes Win64 16B stack alignment & harmonizes the previously divergent palette)
- **Linux Cairo + X11 (`src/driver/ui_cairo_linux.h`)**: dynamic `dlopen("libX11.so.6")` + `dlopen("libcairo.so.2")` (zero `-dev` headers, zero `-l` linker flags), `cairo_push_group`/`pop_group_to_source` double-buffering, rounded rects, circular slider knobs, round-cap checkmarks, UTF-8 text rendering, with automatic fallback to X11 core protocol on minimal/headless systems. Applied to `src/driver/preview_linux.c` and `src/driver/design.c` (Linux).
- **X11 Core Protocol parity (`pal/linux/cz_ui_x11.c`, `direct_elf_x64.c`, `direct_elf_arm64.c`)**: unifies palettes to `ui_theme.h`; `pal/linux/cz_ui_x11.c` adds `PolyFillArc`/`PolyArc` rounded rects & `PolyLine` checkmarks without adding any libc dependencies.

### Windows 7–11 Compatibility Notes
- Runtime binaries & `direct_pe64.c` remain `OS=6.0 / Subsystem=6.0` (no Windows 10+-only APIs).
- Known `std/` limitations on Windows 7: `std/sqlite.cz` uses `winsqlite3.dll` (built into Win10+), `std/tls.cz` requires KB3140245/TLS 1.2 registry settings on unpatched Win7, `std/bt.cz` lacks native BLE GATT on Win7, and `mfplat.dll`/`winbio.dll` may be absent on Win7 N/KN editions.

## [4.1.0] - 2026-12-29

**Cz-lang v4.1.0 — Hardware, Peripherals & IoT Standard Library** release: adds inline syscall `cz_linux_ioctl` across `direct_elf_{x64,arm64}` & `pal/linux/*.S`, *reachability DCE* for ELF64 dynamic dependencies (stripping `DT_NEEDED` entries from unused `std/` modules), and **11 new modules** (`27` embedded modules total, `716 KB`) for IoT devices and external peripherals.

### New Modules (`std/`, 27 embedded modules)
- **`std/serial.cz`**: cross-OS UART/RS-232/USB-CDC driver (`DCB`/`COMMTIMEOUTS` Win32 & `termios` `TCGETS`/`TCSETS` Linux), plus `serial_read_line`.
- **`std/gpio.cz`**: Linux GPIO chardev ioctl v1 (`gpiochip*`), sysfs PWM & IIO ADC helpers (safe cross-compile stubs on Windows).
- **`std/i2c.cz`** & **`std/spi.cz`**: I2C bus (`/dev/i2c-*`, `I2C_SLAVE=0x0703`) and full-duplex SPI (`/dev/spidev*.*`, `SPI_IOC_MESSAGE(1)`, exact 32B `spi_ioc_transfer` struct).
- **`std/mqtt.cz`**: cross-OS zero-allocation **MQTT 3.1.1** client (`CONNECT`/`CONNACK`, `SUBSCRIBE`/`SUBACK`, `PUBLISH` QoS 0, `PINGREQ`/`PINGRESP`, `DISCONNECT`, `PUBLISH` payload parser).
- **`std/printer.cz`**: ESC/POS builder (text, align, bold, CODE128, QR `GS ( k`, cut), raw TCP port `9100` (JetDirect/LAN/WiFi), Win32 `winspool.drv` (`DOC_INFO_1W`), Linux `/dev/usb/lp0` & `libcups.so.2`.
- **`std/usb.cz`**: HID barcode usage ID → ASCII decoder, Win32 `hid.dll`/`setupapi.dll`/`winusb.dll`, and Linux `libusb-1.0.so.0`.
- **`std/wifi.cz`**: Win32 `wlanapi.dll` + `iphlpapi.dll` (`wifi_service_ready`, `wifi_iface_count`, `net_best_iface_index`) and Linux `/proc/net/wireless` & `/proc/net/dev` reader.
- **`std/bt.cz`**: BLE Advertisement AD-structure parser (`bt_parse_ad_field`), Win32 `bthprops.cpl`, and raw Linux `AF_BLUETOOTH=31` (`BTPROTO_HCI`/`BTPROTO_RFCOMM`) sockets.
- **`std/camera.cz`**: Linux V4L2 driver (`/dev/video*`, `VIDIOC_QUERYCAP`/`S_FMT`/`STREAMON`/`STREAMOFF`) and Windows Media Foundation (`mfplat.dll`, `mf.dll::MFEnumDeviceSources`, `mfreadwrite.dll`).
- **`std/biometric.cz`**: fingerprint readers (Win32 `winbio.dll` / Linux `libfprint-2.so.2`) and document scanners (Linux `libsane.so.1` / Win32 `ole32.dll` COM for WIA).

### Compiler & Runtime
- **`cz_linux_ioctl`** (`x86-64=16`, `AArch64=29`) in `direct_elf_dyn.c`, `direct_elf_x64.c`, `direct_elf_arm64.c`, and `pal/linux/cz_sys_{linux,arm64}.S` (plus `unlink`/`mkdir`/`lseek` in `pal/linux/*.S` for full parity).
- **Reachability DCE (`elf_compute_reachable`)** in `direct_elf_dyn.c`: only `.so` symbols from functions actually reachable from `main`/UI events are emitted into `DT_NEEDED`, turning `examples/iot_gateway.cz` into a pure static ELF64 ARM64 binary (`phnum=3`) that runs directly under `qemu-aarch64` without `libcups`/`libusb`.
- **ABI fix:** corrected the DLL export of `MFEnumDeviceSources` from `mfplat.dll` to **`mf.dll`** (caught by live test `STATUS_ENTRYPOINT_NOT_FOUND`).

## [4.0.0] - 2026-12-29

**Cz-lang v4.0.0 GA — Security Hardening, Cross-OS Parity, Monolith Decomposition & Production Readiness** release: completes all 5 stabilization audit waves (`v3.6.0`–`v4.0.0`) with zero remaining P0/P1 issues.

### Security & Stability (Waves 1–3)
- **Parser recursion cap (`CZ015`)** in `src/frontend/parser.c` (`CZ_MAX_PARSE_DEPTH = 256`), preventing stack overflows on deeply nested input (`10,000` parentheses).
- **`src/driver/pkg.c` hardening**: package name validation & anti path-traversal (`..`, `/`, `\`), `cz.toml` upsert deduplication, strict HTTP `200` status check, `10s` socket timeout, chunked decoding, and rejection of directories/files >64 MB in `pkg_read_file()`.
- **Safe process execution in `src/driver/build.c`**: replaced `popen()` with `pipe()`+`fork()`+`execv()`+`waitpid()` (`EINTR`-safe) and atomic `lm_add()` writes.
- **Unified limits (`src/common/limits.h`)**: aligned `CZ_UI_TEXT_CAP = 512` and `CZ_UI_MAX_NODES = 256` across all emitters (`direct_pe64`, `direct_elf_x64`, `direct_elf_arm64`), `preview`, `design`, and `pal/`.
- **Error & parsing hygiene**: removed all `atoi()` calls in `src/` (replaced with `cz_parse_int_checked()`), explicit OOM flags on `DirectBin`/`FixList`/`A64FixList`, depth-aware JSON parser in `src/driver/lsp.c`, and `#if target.os == "linux"` guard in `examples/serial_reader.cz`.

### Correctness, Cross-OS Parity & Stdlib Depth (Waves 2 & 5)
- **Heap-grown `ElfDynTable`** in `src/backend/direct_elf_dyn.c`: removes static caps of `256` externs / `128` dynamics / `16` `.so` libraries (tested with `140` externs across `20` `.so` files on `linux-x64` & `linux-arm64`).
- **Windows PE64 `.cz.map` debug map** (`direct_emit_pe64_map`): emits `SOURCE`, `FN <rva> <va> <name>`, and `LINE <rva> <va> <line>` listings alongside `--direct` `.exe` outputs.
- **`std/` expansions (16 embedded modules)**:
  - `std/json.cz`: depth-aware root key scanner (avoids shadowing nested keys) + `\uXXXX` escapes.
  - `std/tls.cz`: uniform *body-only* contract (`tls_get_body*`) across WinHTTP & OpenSSL + `WinHttpSetTimeouts` (`tls_get_raw_ipv4_ex` remains available on Linux).
  - `std/net.cz`: `net_set_timeout_ms` (`SO_RCVTIMEO`/`SO_SNDTIMEO`) + DNS `tx_id`, `QR == 1`, and `RCODE == 0` checks (`net_dns_parse_a_checked`, `net_dns_resolve_tx`).
  - `std/sqlite.cz`: parameterized bindings against SQL injection (`sql_bind_i64`, `sql_bind_text`, `sql_reset`, `sql_col_str`, `sql_errmsg`).
  - `std/fs.cz`: `fs_append`, `fs_delete`, `fs_mkdir`, `fs_file_size` across Win32 UTF-16 & Linux inline syscalls (`unlinkat`/`mkdirat`/`lseek`).
  - `std/crypto.cz`: streaming `Sha256Ctx` (`sha256_init`/`update`/`final`) + `hmac_sha256` (RFC 2104 / FIPS 198-1, passes RFC 4231 #2 vector).
  - `std/http.cz`: socket timeouts & auto-follow `301`/`302`/`303`/`307`/`308` redirects (`http_get_ipv4_timeout`, `http_parse_location`, `http_get_ipv4_follow`).

### Architecture & CI (Waves 4 & 5)
- **Monolith decomposition**: split `direct_emit.c` (5,663 LOC) into `direct_internal.h`, `direct_buf.c`, `direct_elf_dyn.c`, `direct_pe64.c`, `direct_elf_x64.c`, and `direct_elf_arm64.c`; separated `preview.c` (Windows) and `preview_linux.c` (Linux). No `.c` file > 2,200 LOC.
- **Single CI gate (`tests/verify_ci.ps1`)**: validates zero unsafe-C, zero `atoi()`, LOC limits, Zig `-Werror`, MSVC `/W4 /WX`, Linux GCC `-std=c11 -Wall -Wextra -Wpedantic -Werror`, and ASan/LSan/UBSan (`cz test tests/golden` + `test_fuzz.c`).

## [3.5.0] - 2026-12-29

**Cz-lang v3.5.0 — DWARF v4 `.debug_line`, Native HTTPS/TLS (`std/tls.cz`) & HTTP Package Registry (`cz pkg fetch`)** release: closes the three largest remaining gaps with pure zero-dependency implementations — a full DWARF v4 line table for `addr2line`/`readelf -wL`/`gdb`, a cross-OS HTTPS/TLS client (`winhttp.dll` Windows / `libssl.so.3` Linux), and an HTTP/directory package registry client with automatic SHA-256 verification.

### Key Features
- **DWARF v4 `.debug_abbrev`, `.debug_info` & `.debug_line` (`src/ir/{ir.h,ir_gen.c}`, `src/backend/direct_emit.c`)**:
  - Tracks source line numbers (`IrInstr.line`) and filename (`IrModule.source_file`) directly from the AST into both `--direct` emitters (`linux-x64` & `linux-arm64`).
  - Emits a complete DWARF v4 compilation unit with ULEB128/SLEB128 so `readelf -wL` & `addr2line -e <elf> -f <addr>` display the original `.cz` filename and source lines while keeping `phnum=3` for static binaries.
- **Native HTTPS/TLS 1.2/1.3 (`std/tls.cz`, 16 embedded modules, `347,131 B`)**:
  - Cross-OS `tls_get_ipv4_ex` API (plus `tls_get` / `tls_get_ex` on Windows), using built-in `winhttp.dll` on Windows and `libssl.so.3` via dynamic `.so` FFI on Linux (CA certificate verification enabled by default, with dev option `verify_cert: false` for self-signed loopback).
  - Verified live HTTPS loopback `HTTPS_TLS_OK` on Windows & Linux x64.
- **HTTP & Directory Package Registry (`src/driver/pkg.c`, `build.ps1`)**:
  - Adds `cz pkg fetch <name> --registry=<url_or_dir> [--cache=.cz_cache]` using native WinSock2/POSIX sockets, reading `index.txt` (`name|version|sha256|rel_path`), verifying FIPS 180-4 SHA-256 prior to install (rejecting tampered packages with `CZ070`), and updating `cz.toml`.

## [3.4.0] - 2026-12-29

**Cz-lang v3.4.0 — UDP Sockets, DNS RFC 1035 Resolver, Native SQLite3 (`std/sqlite.cz`) & ELF64 `.symtab` Debug Symbols** release: adds cross-OS zero-libc UDP DNS resolution, a native zero-external-dependency SQLite3 driver (`winsqlite3.dll` Windows / `libsqlite3.so.0` Linux dynamic `.so`), and ELF64 symbol tables (`.text`, `.symtab`, `.strtab`, `.shstrtab`) in both `--direct` emitters (`linux-x64` & `linux-arm64`).

### Key Features
- **UDP Sockets & RFC 1035 DNS Resolver (`std/net.cz`, `pal/linux/`, `direct_emit.c`, `preview.c`)**:
  - Adds syscalls `cz_linux_sendto` (`x86-64=44`, `AArch64=206`) & `cz_linux_recvfrom` (`x86-64=45`, `AArch64=207`) plus Win32 `sendto`/`recvfrom`.
  - Adds `net_udp_open`, `net_udp_sendto`, `net_udp_recvfrom`, `net_dns_build_query`, `net_dns_parse_a`, and `net_dns_resolve_via` (tested live with loopback DNS on Windows, Linux x64, and Linux ARM64 QEMU).
- **Cross-OS SQLite3 Driver (`std/sqlite.cz`, 15 embedded modules, `307,044 B`)**:
  - API: `sql_open`, `sql_close`, `sql_exec`, `sql_prepare`, `sql_step`, `sql_col_i64`, `sql_col_text`, `sql_finalize`.
  - Windows uses built-in `winsqlite3.dll`; Linux uses `libsqlite3.so.0` via dynamic `.so` FFI `--direct` (tested live `:memory:` `CREATE TABLE` + `INSERT` + `SELECT SUM(v)` = `42` on Windows & Linux x64).
- **ELF64 `.symtab` / `.strtab` / `.shstrtab` (`src/backend/direct_emit.c`)**:
  - `append_elf64_symtab()` includes `_start` and all Cz-lang function names in `--direct linux-x64` & `linux-arm64` binaries so `readelf -s` / `nm` / `objdump` directly recognize original symbols (keeping `phnum=3` for static binaries).

## [3.3.0] - 2026-12-29

**Cz-lang v3.3.0 — Zero-Alloc `std/crypto.cz` (CRC32/FNV-1a/SHA-256), Full HTTP/1.1 Server+POST+Chunked & `net_parse_ipv4` / `fs_exists`** release: expands the embedded standard library to **14 pure Cz-lang modules** (zero-CRT, zero-malloc) and adds a cross-OS HTTP/1.1 JSON server example (`examples/http_server.cz`).

### Key Features
- **New `std/crypto.cz` Module (14 embedded modules, `258,167 B`)**:
  - `crc32_ieee` (CRC-32 IEEE 802.3, `"123456789"` vector = `0xCBF43926`), `fnv1a_64` (64-bit FNV-1a), and `sha256_hash` (FIPS 180-4 SHA-256, `"abc"` vector verified across `win-x64`, `linux-x64`, and `linux-arm64` QEMU).
- **`std/http.cz` Expansion & `examples/http_server.cz`**:
  - Client: `http_post_json_ipv4`, `http_find_header_val`, `http_is_chunked`, `http_decode_chunked` (RFC 9112), and refactored `http_content_length`.
  - Server: `http_parse_req_line`, `http_build_response`, `http_send_response`.
  - `examples/http_server.cz`: zero-CRT HTTP/1.1 server serving `GET /status` JSON & `POST /echo` (incrementally computes body CRC32 until full `Content-Length` arrives; tested live on Windows, Linux x64, and Linux ARM64 QEMU).
- **`std/net.cz` & `std/fs.cz`**:
  - `net_parse_ipv4(s, out)` for libc-free dotted-decimal IPv4 parsing.
  - `fs_exists(path)` across Windows (`CreateFileW`) and Linux (`cz_linux_open`).

## [3.2.0] - 2026-12-29

**Cz-lang v3.2.0 — Zero-Alloc `std/http.cz`, `SO_REUSEADDR` Socket Parity, `\{`/`\}` Escapes & `str{ ptr, len }` Literals** release: adds a zero-allocation cross-OS HTTP/1.1 client (`win-x64`, `linux-x64`, `linux-arm64`), fixes `TIME_WAIT` port reuse in `std/net.cz` (`cz_linux_setsockopt` / Win32 `setsockopt`), supports `\{` & `\}` escapes in string literals so JSON no longer requires `{{...}}`, and permits direct `str{ ptr: ..., len: ... }` construction.

### Key Features
- **`std/http.cz` Library & `examples/http_client.cz` (13 embedded modules)**:
  - `http_build_get`, `http_build_post_json`, `http_send_raw`, `http_get_ipv4`, `http_status_code`, `http_body_offset`, `http_content_length` built on `std.net` + `std.strbuf` (zero-CRT, zero-malloc).
  - Embedded into `src/driver/embedded_std.h` via `scripts/gen_embedded_std.ps1` (13 modules, 191,199 bytes).
- **`setsockopt` & `SO_REUSEADDR` Support (`std/net.cz`, `pal/linux/`, `direct_emit.c`, `preview.c`)**:
  - Adds syscall `cz_linux_setsockopt` (`SYS_setsockopt=54` x86-64 / `208` AArch64) and Win32 `setsockopt`, automatically enabled in `net_tcp_listen()`.
  - Ensures the `echo_srv.cz` server can immediately re-bind (`x64` → `arm64`) without `errno=98 EADDRINUSE` (`TIME_WAIT`).
- **`\{` & `\}` Escapes in String Literals (`src/frontend/{lexer.c,parser.c,czi_parser.c}`)**:
  - JSON literals can now be written as `"\{\"ok\": true\}"` without doubling braces into `{{...}}`.
- **`str{ ptr: ..., len: ... }` Construction (`src/frontend/sema.c`, `src/ir/ir_gen.c`)**:
  - Allows zero-copy slicing from raw byte buffers into `str` (e.g., passing an HTTP body to `std.json`).

## [3.1.0] - 2026-12-29

**Cz-lang v3.1.0 — Readable `.text`, Zero-Alloc `std/{arena,strbuf,json}`, Dynamic `tab`/`list` Direct-Emit & Linux X11 Timer Fix** release: adds direct widget text reads from Cz logic, expands the embedded standard library with zero-heap-allocation utilities, removes hardcoded `/3` & `&3` segment-count constants in direct UI emitters, and fixes a `SIGSEGV` crash on `linux-x64 --direct` GUI timers.

### Key Features
- **Readable `Window.widget.text` (`IR_UI_GET_TEXT`)**:
  - Frontend (`src/frontend/{ast.h,sema.c}`), IR (`src/ir/{ir.h,ir_gen.c}`), `pal/win/cz_ui_win.c`, `pal/linux/cz_ui_x11.c`, `src/driver/preview.c` (Windows & Linux VMs), and backends `emit_x64_win.c`, `emit_x64_linux.c`, `emit_arm64.c`, and `direct_emit.c` (PE64, ELF64 x86-64, ELF64 AArch64) now support reading `Window.widget.text` as `str`.
- **New Zero-Allocation Standard Library Modules (12 embedded modules)**:
  - `std/arena.cz`: linear bump allocator (`Arena`, `arena_init`, `arena_align_up`, `arena_alloc`, `arena_reset`, `arena_remaining`).
  - `std/strbuf.cz`: string builder & decimal/hex formatter (`StrBuf`, `strbuf_init`, `strbuf_clear`, `strbuf_push_byte`, `strbuf_push_str`, `strbuf_push_u64`, `strbuf_push_i64`, `strbuf_push_hex_u8`, `strbuf_eq`).
  - `std/json.cz`: zero-alloc flat JSON reader (`json_find_key_val_pos`, `json_get_i64`, `json_get_bool`, `json_copy_str`).
  - Embedded into `src/driver/embedded_std.h` via `scripts/gen_embedded_std.ps1` (12 modules, 159,318 bytes).
- **Dynamic `tab`/`list` Segment Count & Row Clamping (`src/backend/direct_emit.c`)**:
  - Removes hardcoded `/3` & `&3` in PE64 Win32, ELF64 x86-64 X11, and ELF64 AArch64 X11 with runtime `|`/`\n` separator counting and row clamping.
- **Dynamic Port in `examples/net_diag/main.cz`**:
  - Reads the target port directly from `parse_i64(NetDiag.inpPort.text)` (passes live loopback on Windows & Linux WSL).

### Bug Fixes
- **Fix `SIGSEGV` on `linux-x64 --direct` GUI timers (`src/backend/direct_emit.c`)**: removed a stray Win32 `SetTimer` / `FIX_LEA_UI_HWND` block in the ELF64 x86-64 X11 emitter (Linux timers are already handled by `SYS_poll`).
- **Fix `tab` segment count loop in `direct_emit.c`**: corrected `jb`→`pt_cnt`/`lt_cnt` branch ordering so all `|`/`\n` delimiters are counted accurately without over-looping.

## [3.0.0] - 2026-12-29

**Cz-lang v3.0.0 — Full Dynamic `.so` FFI Parity (x86-64 & AArch64) & Direct-Emit UI Highlighting** release: brings external-linker-free `.so` dynamic linking to `linux-arm64 --direct` and adds active `tab` & `list` visual indicators directly across all three machine-code emitters (`win-x64`, `linux-x64`, `linux-arm64`).

### Key Features
- **Dynamic `.so` FFI on `linux-arm64 --direct` (`src/backend/direct_emit.c`)**:
  - When a `--target=linux-arm64` program calls non-syscall `extern` symbols (e.g. `libc.so.6`, `libm.so.6`), the emitter automatically outputs a 7-`phnum` dynamic ELF64 AArch64 binary (`PT_PHDR`, `PT_INTERP` `/lib/ld-linux-aarch64.so.1`, `PT_LOAD` page-0/RX/R/RW, `PT_DYNAMIC`, `.dynstr`, `.dynsym`, SysV `.hash`, `.rela` `R_AARCH64_GLOB_DAT (1025)`, `.got`, 12-byte PLT trampolines `adrp x16; ldr x16, [x16, #off]; br x16`, `DF_1_NOW`).
  - Filters to symbols actually used (`ext_used[256]`) so binaries using only `cz_linux_*` syscalls remain pure static zero-libc 3-`phnum` binaries.
- **Active `tab` & `list` Visual Indicators in `direct_emit.c`**:
  - Adds an active-segment bottom accent bar for `tab` widgets and an active-row highlight marker for `list` widgets directly in PE64 Win32, ELF64 x86-64 X11, and ELF64 AArch64 X11 (matching `pal/` and `preview.c`).

## [2.9.0] - 2026-12-29

**Cz-lang v2.9.0 — Ergonomic Buffers, Interactive GUI Controls, Timers & Real-World NetDiag** release: resolves every ergonomic and runtime-parity gap discovered while building the first real networking application (`examples/net_diag/`).

### Key Features
- **Array Literals & Raw Pointer Indexing (`src/frontend/{ast.h,parser.c,lower_v2.c,sema.c}`, `src/ir/ir_gen.c`)**:
  - Supports array literals `[e0, e1, ...]` and repeat syntax `[val; N]` (automatic zero-init optimization for `[0; N]`).
  - Supports read/write indexing on typed pointers `*T` (`buf[i]`), eliminating struct wrappers for stack/FFI buffers.
- **Full Advanced Widget Interaction, `.value`, `.change` & `Window.timer`**:
  - Frontend/IR: `Window.widget.value` (`IR_UI_GET_VALUE`, `IR_UI_SET_VALUE`), `on Window.widget.change` events, and `on Window.timer` with `tick: <ms>` on `window`.
  - `pal/win/cz_ui_win.c` & `pal/linux/cz_ui_x11.c`: `slider` dragging, `tab` segments (`|`), mouse/arrow `list` selection (`|`), multiline `Enter` editing in `textarea`, plus **`cz_linux_poll`** (`SYS_poll=7` x86-64 / `SYS_ppoll=73` AArch64) for zero-libc X11 timer event loops.
  - `src/driver/preview.c`: full Windows (`WM_TIMER`) & Linux (`poll()`) interactivity, plus `lvm_call_extern()` fix wiring up `socket`, `connect`, `bind`, `listen`, `accept`, `clock_gettime`, `nanosleep`, and `poll` syscalls.
  - `src/backend/{direct_emit.c,emit_x64_win.c,emit_x64_linux.c,emit_arm64.c}`: parity for `tick:`, `SetTimer`/`WM_TIMER`/`SYS_poll`/`SYS_ppoll`, `slider`/`tab`/`list`/`textarea` hit-testing, and `Enter` → `\n` in `KeyPress`/`WM_CHAR`.
- **Real-World Reference App `examples/net_diag/`**: `main.czi`, `main.cz`, and `echo_srv.cz` — a zero-CRT TCP loopback + Hex Inspector utility (passes live loopback on Windows & Linux WSL; builds for `win-x64`, `linux-x64`, `linux-arm64`).

## [2.8.0] - 2026-12-29

**Cz-lang v2.8.0 — Dynamic `.so` FFI, Complete Widget Suite & Native `linux-arm64` Distribution** release: closes all three remaining notes from v2.7.0 — dynamic `.so` loading on ELF64 x86-64 `--direct` without `ld`/`gcc`/`zig`, addition of `textarea`, `tab`, and `list` widgets synced end-to-end with `cz design`, and a `qemu-aarch64`-verified native `linux-arm64.tar.gz` release package.

### Key Features
- **Dynamic `.so` FFI on Linux `--direct` (`src/backend/direct_emit.c`)**:
  - When a `--target=linux-x64` program calls non-syscall `extern` symbols (e.g. `extern "libc.so.6" fn puts`, `strlen`, `fflush`, or `extern "libm.so.6" fn sqrt`), the emitter directly outputs a standard dynamic ELF64 binary (`PT_PHDR`, `PT_INTERP`, `PT_LOAD` page-0/RX/R/RW, `PT_DYNAMIC`, `.dynstr`, `.dynsym`, SysV `.hash`, `.rela`, `.got`, 6-byte `FF 25` PLT trampolines, `DF_1_NOW`) with no external linker.
  - Programs using only `cz_linux_*` syscalls (including `std.sys`) still produce pure static zero-libc 3-`PT_LOAD` ELF64 binaries (~12 KB) — unused `extern` symbols (like the IR's default `ExitProcess` stub) never pollute `DT_NEEDED`.
- **Advanced `textarea`, `tab`, `list` Widgets & `cz design` Sync**:
  - Adds `UI_NODE_TEXTAREA = 9`, `UI_NODE_TAB = 10`, `UI_NODE_LIST = 11` across `std/ui.cz` (re-embedded into `src/driver/embedded_std.h`), `pal/win/cz_ui_win.c`, `pal/linux/cz_ui_x11.c`, `src/driver/preview.c` (Windows & Linux), `src/backend/direct_emit.c` (Win32, Linux x64, Linux ARM64), `src/driver/lsp.c`, and `editors/vscode/syntaxes/cz.tmLanguage.json`.
  - Syncs all `progress`, `slider`, `textarea`, `tab`, and `list` widgets (rendering, layout heights, import & round-trip `value:` serialization) into `src/driver/design.c` on both Windows (`DZ_*`) and Linux (`LX_*`).
- **Native `linux-arm64` Release Package (`scripts/package_linux.ps1`)**:
  - Cross-compiles the `cz` compiler for `aarch64-linux-musl` (`zig cc -std=c11 -Wall -Wextra -Wpedantic -Werror -O2`), smoke-tests execution via `qemu-aarch64`, and packages `dist/cz-lang-v2.8.0-linux-arm64.tar.gz` alongside `linux-x64.tar.gz` and `win-x64.zip`.

## [2.7.0] - 2026-12-29

**Cz-lang v2.7.0 — Ecosystem, Real-World App, Fuzz Hardening & Linux Release** release: expands the standard library (`std/math`, `std/time`, `std/fmt`, `std/net` embedded in the single binary), adds `progress` & `slider` widgets across all GUI runtimes, builds the real-world `examples/serial_monitor/` app, adds a C11 fuzzer (10,000 random cases), VS Code extension, GitHub Actions CI, and Linux release packaging script.

### Key Features
- **Extended Standard Library (Embedded in `cz.exe`)**:
  - `std/math.cz`: `abs`/`min`/`max`/`clamp` (`i64`/`f64`), `sqrt_f64` (IEEE-754 Newton-Raphson), `pow_i64`, `gcd_i64`, `lerp_f64`.
  - `std/time.cz`: `time_now_ms`/`time_now_us`/`time_sleep_ms` (`QueryPerformanceCounter`/`Sleep` on Windows; `clock_gettime`/`nanosleep` syscalls on Linux x64 & ARM64).
  - `std/fmt.cz`: `str_eq`, `str_starts_with`, `str_find_byte`, `parse_i64`, `fmt_u32_hex`.
  - `std/net.cz`: zero-libc TCP/IPv4 (`ws2_32.dll` on Windows; `socket`/`connect`/`bind`/`listen`/`accept`/`read`/`write`/`close` syscalls on Linux x64 & ARM64).
- **New `progress` & `slider` UI Widgets**: fully supported across `std/ui.cz`, `pal/win/cz_ui_win.c`, `pal/linux/cz_ui_x11.c`, `src/driver/preview.c` (Windows & Linux), and `src/backend/direct_emit.c` (Win32, Linux x64, Linux ARM64).
- **Real-World Reference App (`examples/serial_monitor/{main.czi,main.cz}`)**: cross-platform *Serial Monitor GUI* with port input, connect/clear buttons, buffer progress bar, auto-scroll checkbox, and XOR checksum validation.
- **Fuzz Hardening (`tests/test_fuzz.c`)**: 10,000 random iterations (5,000 `*.cz` + 5,000 `*.czi`) against lexer, parser, sema, and `czi_parser` with zero crashes.
- **Ecosystem & Automation**: VS Code extension (`editors/vscode/`), GitHub Actions CI (`.github/workflows/ci.yml`), and Linux packaging script (`scripts/package_linux.ps1` → `dist/cz-lang-v2.7.0-linux-x64.tar.gz`).

## [2.6.0] - 2026-12-29

**Cz-lang v2.6.0 — True Single-Binary Self-Contained Toolchain** release: makes a single `cz.exe` file completely standalone by default across every primary workflow — no `--direct` flag, no external `std/` folder, no NASM/MSVC/`zig`/`ld` — with `regalloc --opt=1` in the direct emitter, X11 `--direct` keyboard input, an expanded ARM64 mini-assembler, and a direct PE64 emitter in `compiler/cz_bootstrap.cz`.

### Key Features
- **Default `--direct` (`src/main.c`)**: `cz build` and `cz run` now default to `ASM_TOOL_DIRECT` for `win-x64`, `linux-x64`, and `linux-arm64` (`--asm=nasm|ml64` remains available for external assembly inspection).
- **Embedded `std/` (`scripts/gen_embedded_std.ps1`, `src/driver/embedded_std.h`, `src/driver/build.c`, `src/driver/preview.c`)**: all five core `std/*.cz` modules (`device`, `fs`, `mem`, `sys`, `ui`) are embedded directly into the compiler binary as an automatic fallback when no `std/` folder exists on disk — a single `cz.exe` suffices for both compilation and `cz preview`.
- **Linear-Scan Regalloc in `direct_emit` (`src/backend/direct_emit.c`)**: integrates `regalloc_linear_scan_n` under `--opt=1` (x64 `rbx, r12–r15`; ARM64 `x19–x28`, safe around functions containing `IR_ASM`), including an `em_load_rcx_keep_rax` fix for `IR_INDEX_PTR`/`IR_STORE`.
- **X11 `KeyPress` Input Editing & Extended ARM64 Mini-Asm (`src/backend/direct_emit.c`)**: focus + ASCII typing/deletion (`ShiftMask` + `Backspace`) parity for `input` controls in X11 `--direct` GUIs (x86-64 & AArch64), plus `mov`/`add`/`sub`/`db`/`.byte`/`.inst`/`.word` support in the AArch64 mini-assembler.
- **Zero-Tool Direct PE64 in `compiler/cz_bootstrap.cz` (`tests/verify_bootstrap.ps1`)**: `cz_bootstrap` now emits a PE64 `.exe` directly when the output ends with `.exe`, with no `ml64.exe` or `link.exe`, verified bit-for-bit reproducible (`stage2_direct.exe == stage3_direct.exe`).

## [2.5.0] - 2026-12-29

**Cz-lang v2.5.0 — Complete Cross-Target & Self-Hosting Parity** release: closes all three remaining scope notes from v2.4.0 — cross-OS `examples/hello.cz` (`use std.sys`), the direct ELF64 AArch64 emitter (`--direct --target=linux-arm64`) including zero-`libX11` X11 `*.czi` GUIs, plus payload `enum`s (tagged unions + `match` destructuring) and the declarative `*.czi` validator (`CZ013`/`CZ041`) in `compiler/cz_bootstrap.cz`.

### Key Features
- **Cross-OS `examples/hello.cz` (`examples/hello.cz`)**: switched from direct Win32 `kernel32.dll!WriteFile` to `use std.sys` + `sys.println("Halo dari Cz-lang!")`, running identically on Windows (`--direct`, `preview`, NASM/ml64), Linux x86-64 (`--direct`, `preview`), and Linux AArch64 (`--direct` via `qemu-aarch64`).
- **Direct ELF64 AArch64 Emitter (`src/backend/direct_emit.{h,c}`, `src/driver/build.c`)**:
  - `direct_emit_elf64_arm64` emits a three-segment static ELF64 `EM_AARCH64 (183)` binary (`PT_LOAD` RX/R/RW) directly from IR without external toolchains.
  - Supports raw `svc #0` syscalls, globals, `IR_FMT_*` (signed/unsigned/bool), `f32`/`f64`, AAPCS64 mixed GPR+FP ABI (including stack spill for `> 8` arguments), `sret` aggregate returns, AArch64 mini-assembler (`nop`, `ret`, `svc #0`, `brk #0`, `isb`, `dsb sy`, `dmb sy`, `wfi`, `wfe`, `yield`), and zero-`libX11` AArch64 X11 `*.czi` GUIs (`ui_counter`: `14,024 B`, `ui_form`: `14,032 B`, `main.czi`: `14,016 B`).
  - Fixed a `db_pad_to(&rw, 8u)` bug when emitting ELF64 for pure `.czi` modules with no globals (`rw.len == 0`).
- **Self-Hosting Payload `enum` & `*.czi` Validator (`compiler/cz_bootstrap.cz`, `tests/verify_bootstrap.ps1`)**:
  - Payload `enum`s (24B tagged union: `i32` tag at `+0`, payloads at `+8`/`+16`, up to 2 scalar/pointer payloads per variant), `Enum.Variant(e1, e2)` construction, and `match` destructuring.
  - Declarative `*.czi` validator directly inside the bootstrap binary (`TK_COLOR` `#rrggbb`/`#rrggbbaa`, rejects imperative keywords with `CZ013`, rejects duplicate `id:` with `CZ041`).
  - Expanded `VirtualAlloc` arena capacities (`TOK_CAP = 65536`, `AST_CAP = 32768`, `IR_INST_CAP = 131072`, `IR_SLOT_CAP = 65536`); 3-stage bootstrap remains bit-for-bit identical (`stage2 == stage3`).

## [2.4.0] - 2026-12-29

**Cz-lang v2.4.0 — Full Cross-Platform Reach** release: closes all 3 remaining areas from v2.3.0 — native `cz preview` on Linux (IR VM + raw syscalls + zero-`libX11` X11 core protocol), direct `--direct --target=linux-x64` emission for X11 `*.czi` GUIs (~14 KB ELF64 without `zig`/`nasm`/`ld`/`cz_ui_x11.c`), and end-to-end SSE2 `f64` support with a pure integer IEEE-754 converter in `compiler/cz_bootstrap.cz`.

### Key Features
- **Native Linux `cz preview` (`src/driver/preview.c`)**:
  - Full IR VM on Linux with raw syscall shims (`read`, `write`, `open`, `close`, `mmap`, `munmap`, `exit`) so `std.sys`/`std.fs` CLI programs run directly without compiling to `.elf`.
  - `--headless-test` mode (`PREVIEW_OK:platform=linux,nodes=8,handlers=3`) for automated UI tests.
  - Live zero-`libX11` X11 v11 core-protocol UI previewer (`AF_UNIX /tmp/.X11-unix/X0` + `MIT-MAGIC-COOKIE-1` Xauthority), input focus/typing, checkboxes, clickable buttons, and `WM_DELETE_WINDOW`.
- **Direct ELF64 Linux X11 GUI (`src/backend/direct_emit.c`)**:
  - `--direct --target=linux-x64` now emits standalone static ELF64 X11 binaries for `*.czi` and `*.cz` + `*.czi` (`ui_counter`: `14,024 B`, `ui_form`: `14,032 B`, `main.czi`: `14,016 B`) — zero `zig`, `nasm`, `ld`, `cz_ui_x11.c`, `libX11`, or `libc`.
  - Supports `MIT-MAGIC-COOKIE-1` `/tmp/.Xauthority`, draining setup buffers >4 KB (WSLg `:0`), `Expose`, `ButtonRelease` hit-testing, checkbox toggling, `on_load`, `IR_UI_SET_TEXT`, and `IR_UI_MARK_DIRTY`.
- **Self-Hosting `f64` SSE2 Support (`compiler/cz_bootstrap.cz`, `tests/verify_bootstrap.ps1`)**:
  - Adds `TK_FLOAT`, `ND_FLOAT`, `TY_F64 = 15`, a pure integer IEEE-754 binary64 converter (`bt_parse_f64_bits`, libm-free & deterministic across stages), IR opcodes `IR_FADD`..`IR_FGE`/`IR_ITOF`/`IR_FTOI`/`IR_FNEG`, and SSE2 emitters (`addsd`/`subsd`/`mulsd`/`divsd`/`ucomisd`/`cvtsi2sd`/`cvttsd2si`) with full MS x64 `XMM0–XMM3` ABI.
  - Reproducible 3-stage bootstrap remains bit-for-bit identical (`stage2 == stage3`).

## [2.3.0] - 2026-12-29

**Cz-lang v2.3.0 — Comprehensive Correctness & Cross-Platform Parity** release: completes a full audit of all 20 C11 compiler files (Windows Zig, MSVC, and Linux GCC `-Werror`), fixes mixed GPR/XMM SysV ABI handling in `--direct`, adds Windows guard-page stack probes (>= 4096 B) in both x64 backends, enables named arguments, expands the `IR_ASM` mini-assembler to all 16 x86-64 GPRs, adds `input` editing (`WM_CHAR` + focus) in `--direct` GUIs, and enables native `cz test` on Linux.

### Key Features & Fixes
- **Named Arguments (`src/frontend/sema.{h,c}`)**: supports both fully named calls (`sub3(c: 3, a: 1, b: 2)`) and mixed positional-then-named calls (`sub3(4, c: 6, b: 5)`) with in-place reordering before IR lowering (automatically supported across all backends + `--direct` + `preview`). Rejects duplicate names, unknown names, or positional arguments after named ones with `error[CZ024]`.
- **Windows Guard-Page Stack Probe (`src/backend/emit_x64_win.c`, `src/backend/direct_emit.c`)**: automatically emits 4 KB page probes (`sub rsp, 4096; test [rsp], rax`) when frame >= 4096 B so large local arrays (e.g. `[8192]u8`) do not crash with `STATUS_STACK_OVERFLOW`.
- **SysV AMD64 Mixed GPR/XMM ABI Fix (`src/backend/direct_emit.c`)**: separates `gpr` and `xmm` counters in function prologues and `IR_CALL`/`IR_EXTERN_CALL` for `linux-x64` so `fn mix(a: i32, x: f64, b: i32, y: f64)` follows the SysV ABI accurately.
- **Full 16-GPR Mini-Assembler (`src/backend/direct_emit.c`)**: expands `IR_ASM` to all 16 registers (`rax..r15`, `eax..r15d`): `mov r, imm/r`, `add/sub/xor/and/or/cmp/test`, `imul`, `shl/shr/sar` (`cl`/imm), `neg/not/inc/dec`, `push/pop`, `xchg`, `bswap`, `cqo/cdq`, and `db`.
- **Interactive `input` Focus & `WM_CHAR` in Direct PE64 GUI (`src/backend/direct_emit.c`)**: tracks `ui_focus_idx` in `.bss` (0 bytes on disk) so `input` widgets can be clicked and typed into / deleted (ASCII + Backspace) live in `--direct` GUI binaries.
- **Clean Native Linux Compiler (`-Werror`) & `cz test` (`src/driver/build.c`, `src/driver/pkg.c`)**: all 20 C11 files now compile cleanly under native Linux `gcc -std=c11 -Wall -Wextra -Wpedantic -Werror`, and `cz test tests/golden` runs natively on Linux via the `--direct` emitter (`4/4` passing with no external tools).

## [2.2.0] - 2026-12-29

**Cz-lang v2.2.0 — Zero Major Gaps** release: closes all 4 remaining limitations from v2.1.0 (LIFO `defer` + `enum` in the self-hosting compiler, `--direct` `IR_FMT_*`/`IR_ASM`/globals/Win32 GUI `*.czi`, multi-yield `async`/`await` state machine with round-robin interleaving, and an interactive zero-`libX11` X11 GUI for `cz design` on Linux).

### Key Features
- **Self-Hosting LIFO `defer` & `enum` (`compiler/cz_bootstrap.cz`, `tests/verify_bootstrap.ps1`)**:
  - Full LIFO `defer` execution on block exit, `return` (after evaluating the return value), `break`, and `continue`.
  - `enum` declarations and `Enum.Variant` expressions across frontend, sema, and IR lowering.
  - *Sign/zero-extension* fix in `em_ld`/`em_ld_rcx` so sub-64-bit slot loads (negative `i32`, `i8`/`i16`/`u8`/`u16`/`u32`) are not corrupted when `IR_STORE_PTR` writes exactly 4 bytes.
  - Reproducible 3-stage bootstrap remains bit-for-bit identical (`stage2 == stage3`).
- **Direct Machine-Code Emitter v2.2 (`src/backend/direct_emit.c`)**:
  - **String Interpolation & Globals (`IR_FMT_*`, `IR_LOAD_GLOBAL`/`STORE_GLOBAL`/`ADDR_GLOBAL`)**: internal x86-64 `cz_rt_fmt_*` stubs (signed, unsigned, bool, 16 KB ring buffer) and RW/BSS segments for PE64 (`.bss` 0 bytes on disk) and ELF64 (`PT_LOAD 3`).
  - **x86-64 Mini-Assembler (`IR_ASM`)**: supports core instructions (`nop`, `ret`, `syscall`, `cpuid`, `rdtsc`, `pause`, `cli`/`sti`/`hlt`, fences, `int3`, `ud2`, `clc`/`stc`/`cld`/`std`, `push`/`pop`/`xor`/`mov`/`add`/`sub` rax/eax/rcx/ecx/rdx/edx, and `db`) directly with no external assembler.
  - **Direct PE64 Win32 GUI (`*.czi`, `SUBSYSTEM_WINDOWS = 2`)**: `user32.dll` + `gdi32.dll` + `kernel32.dll` import tables, `column`/`row`/`label`/`button`/`input`/`checkbox` layout, `WM_PAINT` rendering, `WM_LBUTTONUP` hit-testing, `on_load`, `IR_UI_SET_TEXT`, and `IR_UI_MARK_DIRTY` without `ml64`/`link`/`zig`/`cz_ui_win.obj` (`ui_counter`: `6,656 B`, `main.czi` only: `5,632 B`, ASLR-safe without `.reloc`).
- **Multi-Yield `async`/`await` State Machine (`src/frontend/lower_v2.c`)**:
  - Splits `async fn` bodies at each `await` statement (`let`, assignment, expression, `return`) into numbered states (`state_idx = 0, 1, ..., M`).
  - Hoists parameters, local `let`/`var` bindings, and inner task frames (`__sub_k`) into `foo__Frame`; returns `false` on each suspend tick and `true` only on completion. Verified with round-robin cooperative interleaving (`ticks=3 log=121212 r1=32 r2=34`).
  - Eliminates spurious `CZ101` (unreachable) warnings when the final segment already ends in `return`.
- **Interactive Linux X11 `cz design` (`src/driver/design.c`)**:
  - Full zero-`libX11` X11 v11 core-protocol implementation on Linux (`AF_UNIX /tmp/.X11-unix/X0` + `MIT-MAGIC-COOKIE-1` Xauthority), toolbar (`+Label`/`+Btn`/`+Input`/`+Check`/`Up`/`Down`/`Del`/`Theme`/`Undo`/`Save`), interactive canvas, drag reorder, inline property inspector, `Ctrl+S` shortcut, and `--headless-test` round-trip. Verified compiling under `gcc -std=c11 -Wall -Wextra -Wpedantic -Werror` with a live window on WSLg `:0`.

### Honest Scope Notes
- `compiler/cz_bootstrap.cz` remains a minimal native compiler for integers/structs/enums/match/for-range/LIFO-`defer`/bitwise ops; `f64`, payload enums, and `*.czi` UI compilation remain in the main C11 compiler (`cz.exe`).
- The `--direct` mini-assembler supports core x86-64 instructions + `db` (rejecting other arbitrary instructions with `CZ052`); `*.czi` UI under `--direct` targets Win32 PE64 (Linux X11 UI uses the zero-libc runtime `pal/linux/cz_ui_x11.c`).
- `async`/`await` uses a cooperative multi-yield state machine (`foo__Frame` + `foo__poll`) schedulable by a userland round-robin executor (no built-in kernel epoll/IOCP threadpool).

## [2.1.0] - 2026-12-29

**Cz-lang v2.1.0 — Full Lowering & Self-Hosting Expansion** release: delivers full generic monomorphization, `trait`/`impl` validation & dispatch, a cooperative async state-machine executor, SSE2 float/double support in `--direct`, Xauthority `MIT-MAGIC-COOKIE-1` auth in `cz_ui_x11.c`, Linux fallback in `cz design`, and `for..in`, `match`, and `defer` parsing in `compiler/cz_bootstrap.cz`.

### Key Features
- **Pre-Sema Lowering v2.1 (`src/frontend/lower_v2.{h,c}`)**:
  - **Generic Monomorphization**: `fn id<T>(x: T) -> T` + `id<i32>(40)` / `id<i64>(100)` monomorphize into `id__i32`/`id__i64` with full AST cloning & `TypeRef` substitution.
  - **Trait / Impl Validation & Dispatch**: validates trait method completeness (`error[CZ060]` when missing) and lowers `Type.method(...)` & `obj.method(...)` calls to `Type__method(...)`.
  - **Async State-Machine Executor**: `async fn foo(params) -> T` generates `struct foo__Frame`, `fn foo__poll(f: *foo__Frame) -> bool`, `fn foo__body(...)`, and a `fn foo(...)` wrapper that polls the frame cooperatively (pollable manually or via `await`).
- **Direct Emitter SSE2 Float/Double (`src/backend/direct_emit.c`)**: adds opcodes `IR_CONST_FLOAT`, `IR_ITOF`, `IR_FTOI`, `IR_FCAST`, `IR_FNEG`, `IR_FADD`/`FSUB`/`FMUL`/`FDIV`, `IR_FCMP_*`, and `XMM0–XMM3` arguments/returns with no external tools.
- **Linux X11 `MIT-MAGIC-COOKIE-1` Auth (`pal/linux/cz_ui_x11.c`)**: reads `~/.Xauthority`/`/tmp/.Xauthority`/`/root/.Xauthority` via raw `openat`/`read`/`close` (zero-libc) before X11 protocol setup; remains compatible with WSLg `:0`.
- **Linux `cz design` Fallback (`src/driver/design.c`)**: supports `--headless-test` round-trips outside Windows.
- **`compiler/cz_bootstrap.cz` Parity**: adds `for x in a..b`, `match`, and the `defer` parser while staying bit-for-bit reproducible (`stage2 == stage3`).

### Fixes
- **Speculative Generic Call Parsing (`src/frontend/parser.c`)**: suppresses diagnostics & rolls back `p->panic`/`diags` while scanning `<...>` in comparison expressions such as `v < 0 && v >= -4095`.
- **`Param.sym_id` Isolation in `lower_async_fn`**: clones the `Param` array for `foo__body` so it does not share `sym_id` with the `foo` wrapper.

### Remaining Limitations (Transparent)
- `defer` in `cz_bootstrap.cz` is only parsed so far (automatic LIFO block execution not yet implemented); payload `enum`s, `float`, and `*.czi` UI remain C11-compiler-only (`cz.exe`).
- `--direct` does not yet support `IR_ASM`, `IR_FMT_*`, or `*.czi` UI (cleanly rejects with `CZ052`).
- The `async` executor uses a cooperative `foo__Frame` + `foo__poll` frame (single-state body); no OS event-loop/epoll/IOCP scheduler or multi-yield inside one function yet.
- `cz design` provides an interactive GUI on Windows (Win32/GDI) and `--headless-test` validation mode on Linux.

## [2.0.0] - 2026-12-29

Major release **Cz-lang v2.0.0 — Full Ecosystem & Zero-Limit Architecture**: removes all major v1.x roadmap limitations (XMM FFI, ARM64 register allocator, zero-libc native Linux X11 UI, two-way visual form designer, direct PE64/ELF64 emitter without external tools, bitwise self-hosting parity, v2.0 syntax foundations, LSP server, and local SHA-256 package manager).

### Key Features
- **XMM Float/Double FFI Trampoline (`src/driver/preview.c`)**: W^X MS x64 ABI trampoline (up to 16 arguments), copying `args[0..3]` into GPRs & `XMM0–XMM3` and capturing `RAX`/`XMM0` return values. Tested live against `ucrtbase.dll` (`sqrt`, `pow`, `ldexp`, `fmaf`).
- **ARM64 Linear-Scan Register Allocator (`src/backend/regalloc.{h,c}`, `emit_arm64.c`)**: allocates up to 10 callee-saved AArch64 registers (`x19–x28`). Loop stack references drop from `46 -> 10` (`--opt=0` → `--opt=1`), verified live under `qemu-aarch64`.
- **Zero-libc Native Linux X11 UI Runtime (`pal/linux/cz_ui_x11.c`, `emit_x64_linux.c`, `emit_arm64.c`)**: core X11 protocol directly over `AF_UNIX` (`/tmp/.X11-unix/X0`) using raw syscalls (`socket`/`connect` added to `cz_sys_linux.S` & `cz_sys_arm64.S`). Identical 48-byte ABI to Win32 `cz_ui_win.c`, free of `libX11`/GTK/Qt/libc. Removes `CZ051` errors on `linux-x64` (`50,224 B`) & `linux-arm64` (`52,792 B`). Verified live connection & event loop on WSLg `:0`.
- **Two-Way Visual Form Designer (`cz design`, `src/driver/design.{h,c}`)**: Win32/GDI visual editor with toolbar (`+Label`, `+Btn`, `+Input`, `+Check`, `Up`, `Down`, `Del`, `Theme`, `Undo`, `Save`), drag reorder, inline property inspector, `Ctrl+S`/`Ctrl+Z`/`Del` shortcuts, and clean round-trip serialization to `*.czi` (`--headless-test`).
- **Direct PE64 & ELF64 Machine-Code Emitter (`--direct` / `--asm=direct`, `src/backend/direct_emit.{h,c}`)**: emits `direct_hello.exe` (`1,536 B` PE64) and `direct_cf.elf` (`8,193 B` ELF64) straight from IR without `ml64`, `link`, `nasm`, or `zig`.
- **Self-Hosting Parity (`compiler/cz_bootstrap.cz`)**: full bitwise operators (`&`, `|`, `^`, `~`, `<<`, `>>`) pass the 3-stage reproducible bootstrap (`stage2 == stage3` bit-for-bit).
- **v2.0 Foundations (Generics, Traits, Async/Await, LSP, Package Manager)**:
  - Grammar & frontend (`lexer.{h,c}`, `ast.h`, `parser.c`, `sema.c`, `ir_gen.c`): `trait`, `impl ... for`, `async fn`, `await`, and `fn name<T>(...)` / `name<T>(...)`.
  - **LSP Server (`cz lsp`, `src/driver/lsp.{h,c}`)**: JSON-RPC 2.0 `Content-Length` stdio (`initialize`, `didOpen`/`didChange`/`didSave` `CZxxx` diagnostics, `documentSymbol`, `completion`, `hover`, `definition`, `shutdown`).
  - **Package Manager (`cz pkg`, `src/driver/pkg.{h,c}`)**: `add`/`list`/`lock`/`verify` backed by `cz.toml` + `cz.lock` with a pure C11 SHA-256 implementation (FIPS 180-4, zero dependency).

### Fixes & Audit
- **MSVC `/W4 /WX` String Safety**: replaced all `strcpy` calls in `direct_emit.c` and `lsp.c` with bounds-checked `memcpy`/`snprintf`.
- **Parser Hardening**: added a *forward-progress guard* in `parse_program_for_target` (`src/frontend/parser.c`) to prevent infinite loops on malformed input.
- **Linux X11 Setup Buffer**: handles WSLg X11 handshakes > 4 KB using a 16 KB buffer + drain sink.
- **Linux Zero-libc Cross-Compile**: added `-O2 -fno-sanitize=undefined` in `src/driver/build.c` so the `cz_ui_x11.c` runtime stays free of `__ubsan_*` symbols.

### Honest Limitation Notes
- `trait`/`impl`, `async/await`, and `<T>` type parameters are syntactically accepted & lower `await` synchronously (no full monomorphization or non-blocking async state-machine executor yet).
- `--direct` supports the integer/pointer/struct/string/branch/loop/call/syscall subset (no float, `IR_ASM`, `IR_FMT_*`, or `*.czi` UI yet).
- `cz_ui_x11.c` connects to `/tmp/.X11-unix/X0` without `MIT-MAGIC-COOKIE-1` auth and uses the default X11 bitmap font.
- `cz design` currently runs on Windows (Win32/GDI).

## [1.1.0] - 2026-12-29

**Live Preview & Zero-Limit Runtime** release: run UI or CLI programs directly in memory without compiling an `.exe`, dynamic Win32 DLL FFI, dynamic preview limits, and interactive `input` and `checkbox` controls.

### New Features
- **Live UI Previewer (`cz preview`)**: in-memory IR bytecode VM with a native Win32/GDI window, automatic hot-reload (250 ms) & `F5`, and the `--headless-test` flag for CI.
- **Dynamic Win32 DLL FFI in `cz preview`**: runtime `LoadLibraryA` + `GetProcAddress` resolution (cached), support for up to 12 integer/pointer MS x64 ABI arguments, and safe `ExitProcess` interception.
- **`.exe`-Free CLI Mode**: `cz preview <file.cz>` (e.g. `cz preview examples/hello.cz`) executes `fn main()` directly in memory with live Win32 FFI calls.
- **Dynamic Capacities in `preview.c`**: dynamically grown allocations for `nodes`, `files`, `cargs`, and `fmt_buf` (starting at 64 KB); removed the 500k execution-step cap; raised `PV_MAX_CALLS` to 256 and `PV_TEXT_CAP` to 512.
- **End-to-End `input` & `checkbox` Widgets**: full support across `pal/win/cz_ui_win.c` (`CZ_UI_MAX_NODES` 256, `CZ_UI_TEXT_CAP` 512), `emit_x64_win.c`, `preview.c`, and `std/ui.cz`, plus the new `examples/ui_form/{main.czi,main.cz}` demo.

### Fixes
- **Zero-CRT MSVC `pal/win/cz_ui_win.c`**: unified the `wchar_t wbuf` stack buffer in `paint_ui` (avoids `__chkstk`) and used `volatile`-based `cz_zero_bytes` in `cz_ui_run` (avoids `memset` intrinsics under `/O2 /GS- /Zl`).

### Testing & Packaging
- **146/146 passing** on both Zig (`-Werror`) and MSVC (`/W4 /WX`), including live CLI FFI verification (`examples/hello.cz`) plus preview & native builds of `examples/ui_form/main.cz`.
- *Zero-CRT* PE64 GUI sizes (`counter_standalone.exe` / `counter_bound.exe`): MSVC `11,264 B` / `12,288 B`; Zig `13,824 B` / `14,848 B`.

## [1.0.0] - 2026-12-29

First public release of **Cz-lang**, featuring 2-extension discipline (`*.cz` & `*.czi`), a *zero-dependency* C11 bootstrap compiler, cross-architecture (*zero-CRT*) backends, and verified *3-stage reproducible self-hosting*.

### Key Features
- **Language Core (`*.cz`)**: explicit types `i8..u64`, `isize`/`usize`, `f32`/`f64`, `bool`, `str`, `ptr`/`*T`, `[N]T`, `[]T`, `?T`, `Option<T>`, `Result<T, E>`, `struct`, `packed struct`, `sizeof`, `enum` + exhaustive `match` (`CZ033`), LIFO `defer`, `for .. in`, string interpolation `"{expr}"`, auto-deref `p.field` on `*Struct`, inline `asm { ... }`, `use` modules, and `#if target.os/arch`.
- **Pure Declarative UI (`*.czi`)**: *design-first* free of imperative logic (`CZ013`), unique IDs (`CZ041`), optional events (`warn[CZ104]`), reactive `state`, automatic CLI/GUI/hybrid mode, and *zero-CRT* native Win32/GDI runtime (`pal/win/cz_ui_win.c`).
- **Multi-Target & Optimization**:
  - `win-x64` (PE64 console & GUI, MS x64 ABI, NASM & `--asm=ml64`).
  - `linux-x64` (static zero-libc ELF64, SysV AMD64 ABI, verified on WSL Ubuntu).
  - `linux-arm64` (static zero-libc ELF64, AAPCS64, verified live on WSL `qemu-aarch64`).
  - Linear-scan register allocation (`--opt=1`, `rbx`/`r12`–`r15`) on `win-x64` & `linux-x64` (stack traffic `196 -> 40`).
- **Cross-OS Standard Library & PAL**: `std/mem.cz`, `std/sys.cz` (`VirtualAlloc`/`mmap`, `print`/`println`, `exit`), `std/fs.cz` (Win32 UTF-16 `*W` & Linux `openat`/`read`/`write`/`close`), `std/device.cz`, `std/ui.cz`.
- **Developer Experience (DX)**: `cz init [dir]`, `cz.toml` project manifest (entry/target/mode/opt/out), `cz test`, `cz emit-asm`, and `std/`/`pal/`/`cz_ui_win.obj` resolution relative to `cz.exe` for portable bundles.
- **Reproducible Self-Hosting**: `compiler/cz_bootstrap.cz` passes `stage1 -> stage2 -> stage3` with bit-for-bit identical hashes (`SHA256(stage2.exe) == SHA256(stage3.exe)`).
- **Release Distribution**: `scripts/package_release.ps1` builds `dist/cz-lang-v1.0.0-win-x64.zip` + `SHA256SUMS.txt`, complete with a smoke test from an external directory.
