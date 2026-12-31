# Cz-lang Documentation Wiki (`v8.5.0`)

Welcome to the official **Cz-lang** documentation wiki — a *zero-CRT* native systems programming language with a clean two-extension discipline (`*.cz` for logic, `*.czi` for declarative user interfaces).

Every page below reflects the actual implementation of compiler **`v8.5.0`** (`src/`, `pal/`, `std/`, `scripts/`, `examples/`).

## Learning Path (Beginner to Advanced)

1. **Start from scratch** — follow [GUIDE.md](GUIDE.md) to create and run your first project (`cz init`, `cz run`, `cz preview`, `cz design`, and `cz build`).
2. **Learn the core language** — read [LANGUAGE.md](LANGUAGE.md) for types, control flow, `struct`/`enum`/`match`, `defer`, generics, `trait`/`impl`, `async`/`await`, and `#if target.os`.
3. **Build native desktop GUIs** — explore [UI_AND_CZI.md](UI_AND_CZI.md) for all 13 declarative widgets, light/dark themes, window chrome styles (`fixed_dialog`, `dialog`, `resize_dialog`, `tool`, `frameless`, disable min/max/close, `topmost`), title bar icons, live preview, and the Form Designer.
4. **Use the standard library** — browse [STDLIB.md](STDLIB.md) covering all **73 embedded `std/*.cz` modules** (core, collections, scheduler, pure-Cz codecs, OS dialogs, COM/vtable & desktop shell, WebView/JS bridge, IPv4/IPv6 networking, TLS/WS/MQTT, modern crypto/PQC, Web3, barcode/QR/printer, and IoT/hardware).
5. **Master the toolchain & releases** — reference [CLI_AND_TOOLING.md](CLI_AND_TOOLING.md) for every CLI flag, `cz.toml` schema, `cz pkg` (local/HTTP/HTTPS/git), shared libraries (`.dll`/`.so`/`.dylib`), Android APK packaging (`scripts/build_apk.ps1`, zero-NDK/zero-Gradle), PE64 PDB v7.0 & DWARF v4 debugging, the VS Code extension & LSP server, and diagnostic codes `CZ005`–`CZ105`.
6. **Dive into compiler internals** — inspect [ARCHITECTURE_AND_FFI.md](ARCHITECTURE_AND_FFI.md) for the compilation pipeline, zero-CRT ABI, native FFI (`extern`), inline `asm`, `wasm32`, tree-shaking/regalloc optimizations, and platform limitations.

## Complete Documentation Index

| Page | Summary |
| :--- | :--- |
| [GUIDE.md](GUIDE.md) | Quick-start guide, installation/build instructions, daily workflow, and first CLI & GUI apps. |
| [LANGUAGE.md](LANGUAGE.md) | Complete `*.cz` language reference: keywords, types, operators, `struct`/`packed struct`/`enum`/`match`, `defer`, generics, `trait`, `async`/`await`, `#if` preprocessor. |
| [UI_AND_CZI.md](UI_AND_CZI.md) | Complete `*.czi` UI reference: 13 widgets, layout, colors/themes, window chrome styles & Min/Max/Close controls, title bar/taskbar icons, `on` events, live preview & Form Designer. |
| [STDLIB.md](STDLIB.md) | Full catalog of all 73 embedded `std/*.cz` modules (including codecs, `std.com`, `std.desktop`) with exported function listings and usage examples. |
| [CLI_AND_TOOLING.md](CLI_AND_TOOLING.md) | CLI subcommands, build flags, `cz.toml`, `cz pkg`, PDB/`.cz.map`/DWARF debugging, VS Code/LSP, 11-target matrix (including Android APK), and `CZxxx` diagnostic codes. |
| [ARCHITECTURE_AND_FFI.md](ARCHITECTURE_AND_FFI.md) | Compiler pipeline, zero-CRT runtime, cross-OS ABI, Windows/Linux FFI, `wasm32`/WASI, optimizations, 3-stage bootstrap, and known limitations. |
| [BENCHMARKS.md](BENCHMARKS.md) | Reproducible `v7.8.0` baseline benchmarks (`win-x64`, `linux-x64`, `wasm32`), compiler footprint savings, and Phase 1 optimization targets. |
| [SPEC_v0.1.md](SPEC_v0.1.md) | Initial formal EBNF grammar specification, operator precedence, and Architecture Decision Records (ADRs). |
| [RELEASE_PLAN_v1.0.md](RELEASE_PLAN_v1.0.md) | Historical `v1.0.0` release-readiness checklist. |

## Reference Examples Index (`examples/`)

| Path | Type | Key Highlights |
| :--- | :--- | :--- |
| `examples/hello.cz` | CLI | Minimal cross-OS program (`use std.sys`, `<= 2 KB` with `--no-rsrc`). |
| `examples/android_hello/main.cz` | Android APK | Zero-NDK, zero-Gradle JNI shared library (`libczapp.so`, `call_ptr` → `NewStringUTF`, `liblog.so`) built via `scripts/build_apk.ps1`; verified live on physical ARM64 Android. |
| `examples/serial_reader.cz` | CLI / IoT | UART/serial port reading with `std.serial` & `std.device`. |
| `examples/http_client.cz` | CLI / Net | Zero-allocation HTTP/1.1 client with `std.http` & `std.net`. |
| `examples/http_server.cz` | CLI / Net | Loopback HTTP/1.1 server with `std.http` & `std.net`. |
| `examples/webview_demo.cz` | CLI / WebView | Cross-platform WebView2/WebKitGTK runtime discovery, app-window launcher, and loopback JS↔Cz IPC (`std.webview`). |
| `examples/whatsapp_web.cz` | GUI / WebView | Opens `https://web.whatsapp.com` in a single WebView / Chromium app window with no console (`--mode=gui`, `std.webview`). |
| `examples/iot_gateway.cz` | CLI / IoT | IoT sensor gateway (MQTT/GPIO/I2C/SPI/serial). |
| `examples/crypto_barcode_demo.cz` | CLI | Modern crypto (`aead`, `x25519`, `pqc`) + 1D barcodes & QR/DataMatrix/Aztec. |
| `examples/web3_demo.cz` | CLI / Web3 | Keccak-256, `secp256k1`/`ecrecover`, `ed25519`, BIP-39/32, EIP-1559, RLP/ABI. |
| `examples/wasm_contract.cz` | Wasm32 | Pure WebAssembly module without LLVM or Emscripten. |
| `examples/wasm_wasi.cz` | Wasm32 / WASI | Host `env` & `wasi_snapshot_preview1` (`fd_write`) imports + `f64` math. |
| `examples/wasm_bindgen_demo.cz` | Wasm32 / Bindgen | Built-in `--bindgen` zero-dependency ES module (`.js`) + TypeScript (`.d.ts`) bindings without Rust or Node.js. |
| `examples/wasm_rle_svg_demo.cz` | Wasm32 / SVG | Real-world `wasm32` contract & RLE RGBA→SVG demo (`initSync`, `str` return, `std.json`, `std.strbuf`, `cz_env_now`). |
| `examples/ui_counter/` | GUI | Declarative counter application (`main.czi` + `main.cz`). |
| `examples/ui_form/` | GUI | Multi-widget form with event binding and reactive state. |
| `examples/net_diag/` | GUI + CLI | TCP loopback diagnostics & hex inspector (`echo_srv.cz`). |
| `examples/serial_monitor/` | GUI | Desktop UART serial monitor. |
| `examples/sci_calc/` | GUI | Scientific calculator & unit converter (`sci_math.cz` + `test_cli.cz`). |
| `examples/notes_app/` | GUI | Real-world dogfood notes & inventory app (`std.result`, `std.vec`, `std.map`, `std.dialog`, `std.fs`, `test_cli.cz`). |
