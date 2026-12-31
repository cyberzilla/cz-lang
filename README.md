# Cz-lang (`v8.5.0`)

**Cz-lang** is a self-contained, *zero-CRT* native systems programming language with built-in declarative desktop UI, **73 embedded standard library modules**, and a single-binary compiler that emits native executables, shared libraries (`.dll`/`.so`/`.dylib`), WebAssembly, and zero-NDK/zero-Gradle Android APKs directly — no external linker, assembler, LLVM, JVM, Gradle, NDK, or garbage collector required.

[![Release](https://img.shields.io/badge/release-v8.5.0-2563EB.svg)](https://github.com/cyberzilla/cz-lang/releases/tag/v8.5.0)
[![License: MIT](https://img.shields.io/badge/license-MIT-0F172A.svg)](LICENSE)
[![Targets](https://img.shields.io/badge/targets-11_(PE%20%7C%20ELF%20%7C%20Android%20%7C%20Mach--O%20%7C%20Wasm32)-0D9488.svg)](#platform--target-matrix)

Cz-lang enforces a clean **two-extension discipline** across every project:

- **`*.cz`** — Logic, modules, `struct` / `packed struct`, `enum` / exhaustive `match`, LIFO `defer`, raw pointers, FFI (`extern`), inline `asm`, hardware/IoT access, event handlers, generics `<T>`, `trait` / `impl`, and `async` / `await` syntax.
- **`*.czi` (*Cz Interface*)** — Pure declarative UI layouts (*design-first*, free of imperative logic), rendered natively with anti-aliased **GDI+** on Windows 7–11 and **Cairo/X11** (or zero-dependency raw X11 wire protocol) on Linux.

> **Full Documentation Wiki:** Start at [docs/README.md](docs/README.md) or jump right into [Getting Started (docs/GUIDE.md)](docs/GUIDE.md).
> A zero-`npm`-dependency VS Code extension with a stdio LSP client lives in [editors/vscode/](editors/vscode/).

---

## Why Cz-lang?

| Design Goal | How Cz-lang Delivers |
| :--- | :--- |
| **Single-binary toolchain** | One standalone `cz` / `cz.exe` binary embeds the parser, IR optimizer (`--opt=0\|1\|2\|3\|s\|z`), direct binary emitters, all **73 `std/*.cz` modules** (comment-stripped), live preview VM, two-way Form Designer, formatter, `cz bench`, `cz doc`, `cz bindgen-c`, package manager, and LSP server. |
| **Tiny zero-CRT binaries** | No mandatory libc, CRT, or GC. Whole-program tree-shaking (`ir_shake_unused()`) trims `hello.cz` down to **`<= 2,048 B`** (`--no-rsrc`), `net_diag.exe` from ~83 KB to ~22 KB, and `sci_calc.exe` from ~108 KB to ~79 KB. |
| **Deterministic memory** | Stack-allocated fixed arrays, `std.arena`, caller-buffered collections (`std.vec`, `std.map`, `std.strbuf`, `std.sched`), `sys_alloc` / `sys_free_sized`, and LIFO `defer`. |
| **Native cross-platform GUI** | 13 declarative widgets (including `table`), light/dark themes, native window styles (`normal`, `fixed_dialog`, `dialog`, `resize_dialog`, `tool`, `frameless`), min/max/close/topmost flags, and title bar / taskbar icons on Windows & Linux. |
| **Batteries-included stdlib** | **73 modules** covering OS dialogs, COM/vtable & desktop shell (`std.com`, `std.desktop`), pure-Cz codecs (`deflate`, `bzip2`, `zstd`, `lzma2`, `brotli`, `ppmd7`, `ppmd8`, `rar1`–`rar5`, `xxh64`), JSON, SQLite, IPv4/IPv6 TCP/UDP/DNS/HTTP/TLS/WebSocket/MQTT, modern crypto & post-quantum **ML-KEM-768**, Web3 (`secp256k1`, `ed25519`, BIP-39/32, RLP/ABI, EIP-1559), 1D/2D barcodes (Code 128, EAN-13, QR, DataMatrix, Aztec), and IoT/hardware (UART, GPIO, I2C, SPI, USB/HID, BLE, WiFi, V4L2/MF camera, ESC/POS/ESC/P/ZPL/TSPL printers, biometrics). |
| **Native Android APK (zero-NDK/zero-Gradle)** | Emits 16 KB page-aligned Bionic `ELF64` `.so` libraries (`android-arm64`, `android-x64`) packaged directly via `scripts/build_apk.ps1` (`javac` + `d8` + `aapt2` + `zipalign -P 16` + `apksigner`). Verified live on physical ARM64 Android hardware (~136 KB dual-ABI APK). |
| **COM & indirect calls (`call_ptr`)** | Built-in `fn_addr()` + `call_ptr()` (`IR_CALL_IND`) enables direct COM vtable servers/clients, JNI `JNIEnv*` calls, and callback tables without C glue. |
| **Direct native debugging** | PE64 **CodeView `RSDS` + PDB v7.0** (`-g` / `--debug`) + `.cz.map` on Windows, and `.symtab` + **DWARF v4 `.debug_line`** across all three Linux targets (`x64`, `x86`, `arm64`). |
| **Reproducible self-hosting** | The Cz-lang bootstrap subset in `compiler/cz_bootstrap.cz` verifies deterministic 3-stage builds (`SHA256(stage2.exe) == SHA256(stage3.exe)`). |

---

## Platform & Target Matrix

The production compiler is written in pure **C11 with zero external dependencies** and compiles directly (`--direct`, enabled by default) for **11 targets** (plus `--mode=dll|so|dylib|shared` with `--exports=`):

| Target | Format | Entry / Zero-CRT Exit | GUI (`*.czi`) | Debug Info |
| :--- | :--- | :--- | :--- | :--- |
| `win-x64` | PE64 (`0x8664`) | `ExitProcess` (ASLR / NX) | GDI+ + `.rsrc` + `WM_SETICON` | `-g` → CodeView `RSDS` + PDB v7.0 + `.cz.map` |
| `win-x86` | PE32 (`0x014C`) | `ExitProcess` (`--aslr` opt-in) | GDI+ + `.rsrc` + `WM_SETICON` | `.cz.map` |
| `win-arm64` | PE64 (`0xAA64`) | `ExitProcess` *(header/IAT/`.rsrc` validated)* | Not yet (`CZ055`) | — |
| `linux-x64` | ELF64 (`EM_X86_64`) | Raw `SYS_exit(60)` | Wire X11 / Cairo / Auto + `_NET_WM_ICON` | `.symtab` + DWARF v4 `.debug_line` |
| `linux-x86` | ELF32 (`EM_386`) | `int 0x80` `SYS_exit(1)` | Wire X11 / Cairo / Auto + `_NET_WM_ICON` | `.symtab` + DWARF v4 `.debug_line` |
| `linux-arm64` | ELF64 (`EM_AARCH64`) | Raw `SYS_exit(93)` | Wire X11 / Cairo / Auto + `_NET_WM_ICON` | `.symtab` + DWARF v4 `.debug_line` |
| `android-arm64` | ELF64 (`EM_AARCH64`, 16 KB align) | Bionic `.so` (`libc.so`, `liblog.so`) + `scripts/build_apk.ps1` | JNI / native Android *(verified live on physical ARM64 device)* | — |
| `android-x64` | ELF64 (`EM_X86_64`, 16 KB align) | Bionic `.so` (`libc.so`, `liblog.so`) + `scripts/build_apk.ps1` | JNI / native Android *(header/alignment/signature verified)* | — |
| `macos-x64` | Mach-O 64 (`0x01000007`) | BSD `SYS_exit(0x02000001)` *(experimental CLI; header & ad-hoc `LC_CODE_SIGNATURE` validated)* | Not yet (`CZ055`) | Ad-hoc `CodeDirectory` v0x20400 |
| `macos-arm64` | Mach-O 64 (`0x0100000C`) | BSD `SYS_exit(1)` *(experimental Apple Silicon CLI; 16 KB pages & ad-hoc `LC_CODE_SIGNATURE` validated)* | Not yet (`CZ055`) | Ad-hoc `CodeDirectory` v0x20400 |
| `wasm32` | WebAssembly | Exports / WASI / `--bindgen` (`.js` + `.d.ts`) | — | — |

On Linux GUIs, `--ui=wire` (default) uses a pure zero-dependency X11 wire protocol (no `libX11.so.6` or `libcairo.so.2` required); `--ui=cairo` enables full Cairo anti-aliasing via `dlopen`; `--ui=auto` prefers Cairo and gracefully falls back to wire X11.

---

## Building from Source

### Host Toolchain Requirements
- **C11 host compiler** (choose one): [Zig](https://ziglang.org/) or MSVC BuildTools (`cl.exe` / `ml64.exe` / `link.exe` + Windows SDK).
- **Optional external assembler backends** (only when not using default `--direct`): NASM or `--asm=ml64` for `win-x64`; `zig cc` for cross-compiling external asm Linux targets (plus WSL + `qemu-i386` / `qemu-aarch64` for live emulation tests).

```powershell
# Build the compiler and run the full test suite (Phases 1–6, 3-stage bootstrap, ARM64, golden)
.\build.ps1 -Compiler zig -Test
.\build.ps1 -Compiler msvc -Test

# Run the complete CI gate (unsafe-C/atoi/LOC hygiene + Zig + MSVC + GCC -Werror + ASan/LSan/UBSan + fuzz)
.\tests\verify_ci.ps1

# Build portable release bundles (Windows zip + Linux tar.gz + SHA256SUMS.txt + smoke tests)
.\scripts\package_release.ps1
.\scripts\package_linux.ps1
```

---

## Quick Start & CLI Usage

```powershell
# Create a new project (cz.toml + main.cz) and run it
.\build\cz.exe init my_app
cd my_app
..\build\cz.exe run

# Run a zero-CRT CLI example (hello.exe is <= 2,048 B with --no-rsrc)
.\build\cz.exe run examples/hello.cz
.\build\cz.exe build examples/hello.cz --no-rsrc --out=build/hello.exe

# Live UI preview & instant script execution without compiling to .exe (hot-reload / F5)
.\build\cz.exe preview examples/ui_counter/main.czi
.\build\cz.exe preview examples/ui_counter/main.cz
.\build\cz.exe preview examples/ui_form/main.cz
.\build\cz.exe preview examples/hello.cz

# Two-way Visual Form Designer (drag reorder, inspector, Undo, Ctrl+S -> *.czi)
.\build\cz.exe design examples/ui_form/main.czi

# Standalone cross-compilation with default --direct + embedded std/ (no NASM/MSVC/Zig needed!)
.\build\cz.exe build examples/hello.cz --target=linux-arm64 --out=build/hello_arm64.elf
.\build\cz.exe build examples/ui_counter/main.cz --out=build/counter.exe
.\build\cz.exe build examples/ui_counter/main.cz --target=linux-x64 --ui=cairo --out=build/counter_x64.elf
.\build\cz.exe build examples/ui_counter/main.cz --target=linux-arm64 --out=build/counter_arm64.elf

# Custom Windows metadata, .ico icon, and PE64 CodeView/PDB v7.0 debug symbols
.\build\cz.exe build examples/notes_app/main.cz -g --app-name="Notes" --app-version=1.0.0.0 --company="Cz-lang" --icon=app.ico --out=build/notes.exe

# Web3 (Keccak-256, secp256k1/ecrecover, Ed25519, BIP-39/32, EIP-1559, RLP/ABI)
.\build\cz.exe build examples/web3_demo.cz --out=build/web3_demo.exe
.\build\web3_demo.exe

# Zero-NDK, zero-Gradle Android APK (dual-ABI arm64-v8a + x86_64, 16 KB aligned, ~136 KB)
pwsh -ExecutionPolicy Bypass -File scripts/build_apk.ps1 -InputFile examples/android_hello/main.cz -OutApk build/hello.apk -Abi both

# Shared libraries (.dll / .so / .dylib) with selective exports
.\build\cz.exe build mylib.cz --mode=dll --exports=add,sub --out=build/mylib.dll
.\build\cz.exe build mylib.cz --target=linux-x64 --mode=so --exports=add,sub --out=build/libmy.so

# Direct WebAssembly (.wasm) + zero-dep JS/TypeScript bindings (--bindgen) without Rust/LLVM/Node.js!
.\build\cz.exe build examples/wasm_contract.cz --target=wasm32 --out=build/contract.wasm
.\build\cz.exe build examples/wasm_wasi.cz --target=wasm32 --out=build/wasi_demo.wasm
.\build\cz.exe build examples/wasm_bindgen_demo.cz --target=wasm32 --bindgen --out=build/wasm_bindgen_demo.wasm

# Package manager (local paths, git pinned by commit SHA, HTTP DNS/HTTPS, SHA-256 lockfile)
.\build\cz.exe pkg add mydep path/to/mydep
.\build\cz.exe pkg add mylib --git=https://github.com/user/repo.git --ref=v1.0.0
.\build\cz.exe pkg fetch greet --registry=https://registry.example.local/cz
.\build\cz.exe pkg lock
.\build\cz.exe pkg verify

# Formatter, LSP server (JSON-RPC stdio), and golden test suite
.\build\cz.exe fmt src/ --check
.\build\cz.exe lsp --self-test
.\build\cz.exe test tests/golden
```

**Primary flags:** `--target=win-x64|win-x86|win-arm64|linux-x64|linux-x86|linux-arm64|android-arm64|android-x64|macos-x64|macos-arm64|wasm32`, `--asm=auto|nasm|ml64|direct`, `--mode=cli|gui|dll|so|dylib|shared`, `--exports=<fn1,fn2>`, `--ui=wire|cairo|auto`, `--opt=0|1|2|3|s|z`, `--safe`, `--borrow-check`, `--aslr`, `-g`/`--debug`, `--strip`, `--bindgen`, `--no-rsrc`, `--app-name`, `--app-version`, `--company`, `--icon`, `-o`/`--out=<path>`.
**Tooling subcommands:** `cz fmt [path] [--check]`, `cz lsp [--self-test]`, `cz pkg <list|add|fetch|publish|lock|verify>`, `cz bench`, `cz doc`, `cz bindgen-c`.

---

## Hello World & Declarative UI Example

**CLI (`main.cz`):**
```cz
use std.sys

fn main() -> u32 {
    sys.println("Hello from Cz-lang!")
    return 0
}
```

**Declarative GUI (`app.czi` + `app.cz`):**
```czi
// app.czi — pure declarative layout, zero imperative logic
window ToolWin(title: "Quick Note", width: 420, height: 240, style: "fixed_dialog", maximize: false) {
    column(padding: 14, gap: 8) {
        label(id: lblInfo, text: "Ready", size: 16, bold: true)
        input(id: txtNote, text: "", placeholder: "Type something...")
        button(id: btnApply, text: "Apply")
    }
}
```

```cz
// app.cz — do NOT define fn main() in GUI files (emits warn[CZ105])
use ui "app.czi"

on ToolWin.btnApply.click {
    ToolWin.lblInfo.text = ToolWin.txtNote.text
}
```

---

## Documentation Wiki (`docs/`)

| Document | Topic |
| :--- | :--- |
| [docs/README.md](docs/README.md) | Wiki home, learning path, and full example directory index |
| [docs/GUIDE.md](docs/GUIDE.md) | Quick-start guide, first CLI & GUI apps, daily workflow |
| [docs/LANGUAGE.md](docs/LANGUAGE.md) | Full `*.cz` reference: keywords, types, `struct`/`packed struct`, `enum`/`match`, `defer`, generics, `trait`/`impl`, `async`/`await`, `#if` |
| [docs/UI_AND_CZI.md](docs/UI_AND_CZI.md) | Full `*.czi` guide: 13 widgets, themes, window chrome styles & min/max/close/topmost flags, icons, events, preview & designer |
| [docs/STDLIB.md](docs/STDLIB.md) | Complete catalog of all **73 embedded `std/*.cz` modules** and API summaries |
| [docs/CLI_AND_TOOLING.md](docs/CLI_AND_TOOLING.md) | CLI commands, flags, `cz.toml` schema, `cz pkg`, 11-target matrix (including Android APK), VS Code/LSP, and `CZ005`–`CZ105` diagnostics |
| [docs/ARCHITECTURE_AND_FFI.md](docs/ARCHITECTURE_AND_FFI.md) | Compiler pipeline, zero-CRT ABI, Win32/Linux/Android FFI, `call_ptr`/COM vtables, shared libs, `wasm32`, optimizations, bootstrap, and current limitations |
| [docs/SPEC_v0.1.md](docs/SPEC_v0.1.md) | Initial formal EBNF grammar specification & ADRs |
| [docs/RELEASE_PLAN_v1.0.md](docs/RELEASE_PLAN_v1.0.md) | Historical `v1.0.0` release-readiness checklist |
| [CHANGELOG.md](CHANGELOG.md) | Complete release history through `v8.5.0` |

---

## Repository Structure

- **`docs/`** — complete English wiki and formal specification documents.
- **`src/`** — pure C11 bootstrap compiler (`common/`, `frontend/`, `ir/`, `backend/`, `driver/`).
  - Isolated backends in `src/backend/`: `regalloc.c`, `emit_x64_win.c`, `emit_x64_linux.c`, `emit_arm64.c`, `direct_internal.h`, `direct_buf.c`, `direct_rsrc.c`, `direct_pdb.c`, `direct_elf_dyn.c`, `direct_pe64.c`, `direct_pe32.c`, `direct_pe_arm64.c`, `direct_elf_x64.c`, `direct_elf_x64_cairo.c`, `direct_elf_x86.c`, `direct_elf_x86_cairo.c`, `direct_elf_arm64.c`, `direct_elf_arm64_cairo.c`, `direct_x86.c`, `direct_wasm32.c`.
- **`compiler/`** — self-hosted Cz-lang compiler implementation (`cz_tokens.cz`, `cz_ast.cz`, `cz_parser.cz`, `cz_czi_parser.cz`, `cz_sema.cz`, `cz_ir.cz`, `cz_emit_x64.cz`, `czc_v1.cz`, `cz_bootstrap.cz`).
- **`pal/`** — Platform Abstraction Layer (`pal/win/cz_ui_win.c`, `pal/linux/cz_sys_linux.S`, `pal/linux/cz_sys_arm64.S`).
- **`std/`** — **73 embedded standard library modules**:
  - *Core, Collections, Threads & Scheduler (16):* `arena`, `encoding`, `fmt`, `fs`, `map`, `math`, `mem`, `result`, `sched`, `simd`, `strbuf`, `sync`, `sys`, `thread`, `time`, `vec`
  - *UI, Dialog, COM/Desktop, WebView & Data (14):* `barcode`, `com`, `compress`, `csv`, `desktop`, `dialog`, `image`, `json`, `matrix2d` (QR/DataMatrix/Aztec), `regex`, `sqlite`, `toml`, `ui`, `webview` (WebView2/WebKitGTK discovery, app launcher, loopback JS↔Cz IPC)
  - *Codecs & Compression (15):* `brotli` (full RFC 7932 decoder), `brotli_dict`, `bzip2`, `codec_common`, `deflate`, `lzma2`, `ppmd7` (7-Zip PPMdH), `ppmd8`, `rar1`, `rar2`, `rar3`, `rar5`, `rar_common`, `xxh64`, `zstd`
  - *Networking, Web & ORM (7):* `http`, `mqtt`, `net` (dual-stack IPv4/IPv6 + DNS), `orm`, `tls`, `web`, `ws` (`ws://` & `wss://`)
  - *Crypto, Post-Quantum & Web3 (10):* `aead`, `crypto`, `csprng`, `ed25519`, `pqc` (ML-KEM-768), `secp256k1`, `u256`, `wallet`, `web3`, `x25519`
  - *Hardware & IoT (11):* `biometric`, `bt`, `camera`, `device`, `gpio`, `i2c`, `printer` (ESC/POS, ESC/P, ZPL, TSPL), `serial`, `spi`, `usb`, `wifi`
- **`editors/vscode/`** — zero-`npm`-dependency VS Code extension (TextMate grammar, formatter, preview/design commands, stdio LSP client).
- **`scripts/`** — release packaging & Android APK automation (`package_release.ps1`, `package_linux.ps1`, `build_apk.ps1`, `gen_embedded_std.ps1`).
- **`examples/`** — reference apps & demos (`hello.cz`, `android_hello/main.cz`, `serial_reader.cz`, `http_client.cz`, `http_server.cz`, `iot_gateway.cz`, `webview_demo.cz`, `whatsapp_web.cz`, `ui_counter/`, `ui_form/`, `net_diag/`, `serial_monitor/`, `sci_calc/`, `notes_app/`, `web3_demo.cz`, `wasm_contract.cz`, `wasm_wasi.cz`, `wasm_bindgen_demo.cz`, `wasm_rle_svg_demo.cz`, `crypto_barcode_demo.cz`).
- **`tests/`** — C unit tests, per-phase E2E scripts, 3-stage bootstrap check, ARM64 suite, release verification, and `tests/golden/` (**72 golden tests**).
- **`rencana_blueprint_cz_lang.md`** — original architectural blueprint and phase checklist.

---

## Architecture Highlights

- **Zero-CRT:** Windows entry points (`win-x64` PE64, `win-x86` PE32, `win-arm64` PE64) call `ExitProcess`; Linux x64 uses `SYS_exit(60)`; Linux x86 uses `int 0x80` `SYS_exit(1)`; Linux AArch64 uses `SYS_exit(93)`. No garbage collector — memory is managed deterministically via stack arrays, `std/arena.cz`, `sys_alloc` / `sys_free_sized`, and `defer`.
- **Whole-program tree-shaking (`--opt=1`):** `ir_shake_unused()` strips unreachable functions, globals, externs, and string literals across all 73 embedded modules.
- **Linear-scan register allocation (`--opt=1`):** Poletto–Sarkar allocator over 5 callee-saved registers (`rbx`, `r12–r15`) on `win-x64` and `linux-x64` (~79.6% reduction in `[rbp - N]` stack traffic).
- **UTF-8 everywhere internally:** UTF-16 conversion happens solely at Win32 `*W` API boundaries (`pal/win/` and `std/fs.cz`).
- **Reproducible self-hosting:** run `.\tests\verify_bootstrap.ps1` to verify `SHA256(stage2.exe) == SHA256(stage3.exe)`.

---

## Known Limitations (`v8.5.0`)

- `win-arm64` binaries are structurally validated (PE64 headers, IAT, `.rsrc`) but not yet live-executed; GUI mode is not yet supported on `win-arm64` (`CZ055`).
- `macos-x64` / `macos-arm64` emit Mach-O 64 + ad-hoc SHA-256 `LC_CODE_SIGNATURE` (CLI + `.dylib`), but have not been live-tested on physical macOS hardware; GUI mode is not yet supported (`CZ055`).
- `scripts/build_apk.ps1` currently signs with an auto-generated debug keystore and runs `d8` without `--release`; supply your own release keystore and `d8 --release` before store distribution. (`android-arm64` is verified live on physical ARM64 Android hardware; `android-x64` is structurally verified via `readelf`/`zipalign`/`apksigner`.)
- Physical Win7, native 32-bit x86 CPUs, physical USB/GPIO/I2C/SPI/camera/printer/biometric hardware, and public Web3 mainnet RPC endpoints have not been live-tested in local CI.
- PE64 PDB v7.0 / CodeView `RSDS` output is structurally verified (MSF 7.00, matching GUID, `S_PUB32`, `DEBUG_S_LINES`) but not yet opened directly in WinDbg / `cdb` / `llvm-pdbutil`.

See [docs/ARCHITECTURE_AND_FFI.md](docs/ARCHITECTURE_AND_FFI.md#7-current-platform-limitations--open-areas) for full details.

---

## License

Licensed under the [MIT License](LICENSE) — Copyright (c) 2026 Abu Dzakiyyah.
