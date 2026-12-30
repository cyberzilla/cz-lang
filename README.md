# Cz-lang v7.4.0

**Cz-lang** adalah bahasa pemrograman sistem native *zero-CRT* dengan disiplin dua ekstensi file:
- `*.cz` — logika, modul, struct/packed struct, enum/match, `defer`, akses hardware/FFI, event handler, serta `trait`/`impl`/`async`/`await`/generic `<T>`.
- `*.czi` (*Cz Interface*) — tata letak UI deklaratif murni (*design-first*, bebas logika imperatif, mendukung native anti-aliased **GDI+** di Windows 7–11 dan **Cairo/X11** di Linux).

Dokumentasi & wiki lengkap tersedia di [docs/README.md](docs/README.md) (mulai cepat: [docs/GUIDE.md](docs/GUIDE.md)). Ekstensi VS Code dengan klien LSP stdio *zero-`npm`-dependency* tersedia di [editors/vscode/](editors/vscode/).

Seluruh compiler bootstrap (`build/cz.exe`) ditulis dalam **C11 murni tanpa dependensi eksternal**. File `compiler/cz_bootstrap.cz` dipertahankan sebagai *reproducible Win64 MASM bootstrap subset* (`SHA256(stage2) == SHA256(stage3)`), sementara compiler C11 menjadi jalur produksi penuh lintas **6 target native** (`win-x64`, `win-x86`, `win-arm64`, `linux-x64`, `linux-x86`, `linux-arm64`) plus `wasm32` (termasuk **45 modul `std/*.cz`** ter-embed, UI native GDI+ dengan gaya title bar & ikon di `win-x64`/`win-x86`, serta protokol wire X11 murni zero-dep default `--ui=wire` + Cairo anti-alias opt-in `--ui=cairo|auto` di ketiga target Linux: `linux-x64`, `linux-x86`, `linux-arm64`).

## Persyaratan Toolchain
- **Compiler host C11** (salah satu): [Zig](https://ziglang.org/) atau MSVC BuildTools (`cl.exe` / `ml64.exe` / `link.exe` + Windows SDK).
- **Target Windows x64 (`win-x64`)**: NASM (default sesuai spesifikasi) atau `--asm=ml64` (MSVC lokal).
- **Target Linux (`linux-x64`, `linux-arm64`)**: `zig cc` untuk cross-compile ELF64 statis tanpa libc (plus WSL + `qemu-aarch64` untuk eksekusi uji live).

## Build & Verifikasi Penuh
```powershell
# Build compiler dan jalankan seluruh suite (Fase 1-6, bootstrap 3-stage, ARM64, golden)
.\build.ps1 -Compiler zig -Test
.\build.ps1 -Compiler msvc -Test
# CI gate lengkap (unsafe-C/atoi/LOC + Zig + MSVC + GCC -Werror + ASan/LSan/UBSan)
.\tests\verify_ci.ps1
```

## Pemakaian CLI (`cz.exe`)
```powershell
# Buat proyek baru (cz.toml + main.cz) dan langsung jalankan
.\build\cz.exe init my_app
cd my_app
..\build\cz.exe run

# CLI Windows x64 zero-CRT (~2 KB untuk hello.cz)
.\build\cz.exe run examples/hello.cz

# Live UI Preview & Eksekusi CLI tanpa compile ke .exe (Dynamic XMM Win32 FFI + auto hot-reload / F5!)
.\build\cz.exe preview examples/ui_counter/main.czi
.\build\cz.exe preview examples/ui_counter/main.cz
.\build\cz.exe preview examples/ui_form/main.cz
.\build\cz.exe preview examples/hello.cz

# Visual Form Designer dua arah (drag reorder, inspector, Undo, Ctrl+S -> *.czi)
.\build\cz.exe design examples/ui_form/main.czi

# 1 file cz.exe mandiri (default --direct + std/ embedded — tanpa NASM/MSVC/zig!)
.\build\cz.exe build examples/hello.cz --out=build/hello_direct.exe
.\build\cz.exe build examples/hello.cz --target=linux-arm64 --out=build/hello_arm64_direct.elf
.\build\cz.exe build examples/ui_counter/main.cz --out=build/counter_direct.exe
.\build\cz.exe build examples/ui_counter/main.cz --target=linux-x64 --out=build/counter_x11_direct.elf
.\build\cz.exe build examples/ui_counter/main.cz --target=linux-arm64 --out=build/counter_arm64_direct.elf

# Layout UI deklaratif murni (*.czi berdiri sendiri) & terikat event handler (*.cz + *.czi)
.\build\cz.exe build examples/ui_counter/main.czi --out=build/counter.exe
.\build\cz.exe build examples/ui_counter/main.cz --out=build/counter_app.exe

# Cross-compile ELF64 zero-libc termasuk UI native X11 (*.czi tanpa libX11!)
.\build\cz.exe build examples/ui_form/main.cz --target=linux-x64 --out=build/form_x64.elf
.\build\cz.exe build examples/ui_form/main.cz --target=linux-arm64 --out=build/form_arm64.elf

# Tooling v2.0: LSP server (JSON-RPC stdio) & package manager lokal SHA-256
.\build\cz.exe lsp --self-test
.\build\cz.exe pkg add mydep path/to/mydep
.\build\cz.exe pkg lock
.\build\cz.exe pkg verify

# Paket rilis portabel (Windows zip + Linux tar.gz + SHA256SUMS.txt + smoke test)
.\scripts\package_release.ps1
.\scripts\package_linux.ps1

# Web3 zero-CRT (Keccak-256, secp256k1/ecrecover, Ed25519, BIP-39/32, EIP-1559, RLP/ABI)
.\build\cz.exe build examples/web3_demo.cz --out=build/web3_demo.exe
.\build\web3_demo.exe

# Direct WebAssembly (.wasm) + WASI/host imports tanpa LLVM/Emscripten
.\build\cz.exe build examples/wasm_contract.cz --target=wasm32 --out=build/contract.wasm
.\build\cz.exe build examples/wasm_wasi.cz --target=wasm32 --out=build/wasi_demo.wasm

# Golden test suite
.\build\cz.exe test tests/golden
```

Opsi utama: `--target=win-x64|win-x86|win-arm64|linux-x64|linux-x86|linux-arm64|wasm32`, `--asm=auto|nasm|ml64|direct`, `--mode=cli|gui`, `--ui=wire|cairo|auto`, `--opt=0|1`, `--aslr`, `-g`/`--debug`, `--no-rsrc`, `--app-name`, `--app-version`, `--company`, `--icon`, `--out=<path>`. Subperintah tooling: `cz fmt [path] [--check]`, `cz lsp [--self-test]`, `cz pkg <list|add|fetch|lock|verify>`.

## Struktur Direktori
- `docs/` — **wiki dokumentasi lengkap**: [README.md](docs/README.md), [GUIDE.md](docs/GUIDE.md), [LANGUAGE.md](docs/LANGUAGE.md), [UI_AND_CZI.md](docs/UI_AND_CZI.md), [STDLIB.md](docs/STDLIB.md), [CLI_AND_TOOLING.md](docs/CLI_AND_TOOLING.md), [ARCHITECTURE_AND_FFI.md](docs/ARCHITECTURE_AND_FFI.md), dan [SPEC_v0.1.md](docs/SPEC_v0.1.md).
- `src/` — compiler bootstrap C11 (`common/`, `frontend/`, `ir/`, `backend/`, `driver/`).
  - Backend terisolasi penuh di `src/backend/`: `regalloc.c`, `emit_x64_win.c`, `emit_x64_linux.c`, `emit_arm64.c`, `direct_internal.h`, `direct_buf.c`, `direct_elf_dyn.c`, `direct_pe64.c`, `direct_elf_x64.c`, `direct_elf_arm64.c`, `direct_x86.c`, `direct_pe32.c`, `direct_elf_x86.c`, `direct_wasm32.c`.
- `compiler/` — implementasi compiler self-hosted dalam Cz-lang (`cz_tokens.cz`, `cz_ast.cz`, `cz_parser.cz`, `cz_czi_parser.cz`, `cz_sema.cz`, `cz_ir.cz`, `cz_emit_x64.cz`, `czc_v1.cz`, `cz_bootstrap.cz`).
- `pal/` — Platform Abstraction Layer (`pal/win/cz_ui_win.c`, `pal/linux/cz_sys_linux.S`, `pal/linux/cz_sys_arm64.S`).
- `std/` — **45 modul** standard library embedded dalam Cz-lang: inti, koleksi & scheduler (`mem`, `sys`, `fs`, `arena`, `strbuf`, `encoding`, `math`, `fmt`, `time`, `result`, `vec`, `map`, `sched`), UI/dialog/data (`ui`, `dialog`, `json`, `sqlite`, `barcode`, `matrix2d` QR/DataMatrix/Aztec), jaringan dual-stack IPv4/IPv6 (`net`, `http`, `tls`, `ws` `ws://`/`wss://`, `mqtt`), kriptografi modern, PQC & Web3 (`csprng`, `crypto`, `aead`, `x25519`, `pqc`, `secp256k1`, `ed25519`, `u256`, `wallet`, `web3`), serta hardware/IoT (`device`, `serial`, `gpio`, `i2c`, `spi`, `printer` ESC/POS+ESC/P+ZPL+TSPL, `usb`, `wifi`, `bt`, `camera`, `biometric`).
- `scripts/` — otomasi packaging rilis (`package_release.ps1`).
- `examples/` — contoh referensi (`hello.cz`, `serial_reader.cz`, `http_client.cz`, `http_server.cz`, `iot_gateway.cz`, `ui_counter/`, `ui_form/`, `net_diag/`, `serial_monitor/`, `sci_calc/`, `notes_app/`, `web3_demo.cz`, `wasm_contract.cz`, `wasm_wasi.cz`, `crypto_barcode_demo.cz`).
- `tests/` — unit test C, skrip E2E per fase, bootstrap 3-stage, ARM64, rilis, dan `tests/golden/`.
- `docs/RELEASE_PLAN_v1.0.md` — checklist kesiapan rilis v1.0.0.
- `rencana_blueprint_cz_lang.md` — blueprint arsitektur dan checklist fase proyek.

## Catatan Arsitektur
- **Zero-CRT**: entry point Windows (`win-x64` PE64 / `win-x86` PE32) memanggil `ExitProcess`; Linux x64 memakai `SYS_exit(60)`; Linux x86 memakai `int 0x80` `SYS_exit(1)`; Linux AArch64 memakai `SYS_exit(93)`. Tidak ada garbage collector; memori dikelola deterministik via stack, `std/arena.cz`, `sys_alloc`/`sys_free_sized`, dan `defer`.
- **Tree-shaking DCE (`--opt=1`)**: `ir_shake_unused()` memangkas fungsi/global/extern/string yang tidak terjangkau dari `main` dan handler UI (`net_diag.exe` 83 KB → 22 KB, `sci_calc.exe` 108 KB → 79 KB).
- **Regalloc (`--opt=1`)**: linear scan Poletto–Sarkar atas 5 register callee-saved (`rbx, r12–r15`) pada `win-x64` dan `linux-x64` (~79,6% pengurangan trafik stack `[rbp - N]`).
- **UTF-8 internal**: konversi UTF-16 hanya dilakukan di batas Win32 API `*W` (`pal/win/` dan `std/fs.cz`).
- **Reproducible self-hosting**: jalankan `.\tests\verify_bootstrap.ps1` untuk membuktikan `SHA256(stage2.exe) == SHA256(stage3.exe)`.
