# Wiki Dokumentasi Cz-lang (`v7.4.0`)

Selamat datang di wiki resmi **Cz-lang** — bahasa pemrograman sistem native *zero-CRT* dengan disiplin dua ekstensi file (`*.cz` untuk logika, `*.czi` untuk antarmuka deklaratif).

Seluruh halaman di bawah ini ditulis berdasarkan implementasi aktual compiler **`v7.4.0`** (`src/`, `pal/`, `std/`, `examples/`).

## Peta Belajar (Pemula → Mahir)

1. **Mulai dari nol** — ikuti [GUIDE.md](GUIDE.md) untuk membuat proyek pertama (`cz init`, `cz run`, `cz preview`, `cz design`, dan `cz build`).
2. **Pahami sintaks inti** — baca [LANGUAGE.md](LANGUAGE.md) untuk menguasai tipe, kontrol alur, `struct`/`enum`/`match`, `defer`, generik, `trait`/`impl`, `async`/`await`, dan `#if target.os`.
3. **Bangun aplikasi desktop GUI** — pelajari [UI_AND_CZI.md](UI_AND_CZI.md) untuk 13 widget deklaratif, tema gelap/terang, gaya title bar (`fixed_dialog`, `resize_dialog`, `tool`, `frameless`, disable min/max/close), ikon title bar, serta live preview & Form Designer.
4. **Gunakan standard library** — telusuri [STDLIB.md](STDLIB.md) yang memetakan **45 modul `std/*.cz`** (inti, koleksi, dialog OS, jaringan IPv4/IPv6, TLS/WS/MQTT, kriptografi/PQC, Web3, barcode/QR/printer, serta IoT/hardware).
5. **Kuasai toolchain & rilis** — rujuk [CLI_AND_TOOLING.md](CLI_AND_TOOLING.md) untuk seluruh flag CLI, konfigurasi `cz.toml`, `cz pkg` (lokal/HTTP/HTTPS/git), debugging PE64 PDB v7.0 & DWARF v4, ekstensi VS Code/LSP, serta kamus kode diagnostik `CZxxx`.
6. **Selami arsitektur internal** — buka [ARCHITECTURE_AND_FFI.md](ARCHITECTURE_AND_FFI.md) untuk alur pipeline compiler, ABI zero-CRT, FFI native (`extern`), inline `asm`, `wasm32`, optimasi tree-shaking/regalloc, dan batasan platform.

## Daftar Lengkap Dokumen

| Halaman | Isi Utama |
| :--- | :--- |
| [GUIDE.md](GUIDE.md) | Panduan mulai cepat, instalasi/build, alur kerja harian, dan contoh aplikasi pertama. |
| [LANGUAGE.md](LANGUAGE.md) | Referensi bahasa `*.cz`: keyword, tipe, operator, `struct`/`packed struct`/`enum`/`match`, `defer`, generik, `trait`, `async`/`await`, preprocessor `#if`. |
| [UI_AND_CZI.md](UI_AND_CZI.md) | Referensi UI `*.czi`: 13 widget, layout, warna/tema, gaya title bar & tombol Min/Max/Close, ikon title bar/taskbar, event `on`, live preview & designer. |
| [STDLIB.md](STDLIB.md) | Katalog lengkap 45 modul `std/*.cz` tertanam (embedded) beserta daftar fungsi dan contoh pemakaian. |
| [CLI_AND_TOOLING.md](CLI_AND_TOOLING.md) | Referensi subperintah CLI, flag build, `cz.toml`, `cz pkg`, debugging PDB/`.cz.map`/DWARF, VS Code/LSP, matriks 7 target, dan kode error `CZxxx`. |
| [ARCHITECTURE_AND_FFI.md](ARCHITECTURE_AND_FFI.md) | Pipeline kompilasi, zero-CRT, ABI lintas OS, FFI Windows/Linux, `wasm32`/WASI, optimasi, bootstrap 3-stage, dan batasan saat ini. |
| [SPEC_v0.1.md](SPEC_v0.1.md) | Spesifikasi formal awal grammar EBNF, presedensi operator, dan keputusan arsitektur (ADR). |
| [RELEASE_PLAN_v1.0.md](RELEASE_PLAN_v1.0.md) | Arsip checklist kesiapan rilis `v1.0.0`. |

## Indeks Contoh Referensi (`examples/`)

| Jalur | Jenis | Demonstrasi Utama |
| :--- | :--- | :--- |
| `examples/hello.cz` | CLI | Program minimal lintas OS (`use std.sys`, `<= 2 KB` dengan `--no-rsrc`). |
| `examples/serial_reader.cz` | CLI / IoT | Pembacaan port UART/serial dengan `std.serial` & `std.device`. |
| `examples/http_client.cz` | CLI / Net | Client HTTP/1.1 zero-allocation dengan `std.http` & `std.net`. |
| `examples/http_server.cz` | CLI / Net | Server HTTP/1.1 loopback dengan `std.http` & `std.net`. |
| `examples/iot_gateway.cz` | CLI / IoT | Gateway sensor IoT (MQTT/GPIO/I2C/SPI/serial). |
| `examples/crypto_barcode_demo.cz` | CLI | Kriptografi modern (`aead`, `x25519`, `pqc`) + barcode 1D & QR/DataMatrix/Aztec. |
| `examples/web3_demo.cz` | CLI / Web3 | Keccak-256, `secp256k1`/`ecrecover`, `ed25519`, BIP-39/32, EIP-1559, RLP/ABI. |
| `examples/wasm_contract.cz` | Wasm32 | Modul WebAssembly murni tanpa LLVM/Emscripten. |
| `examples/wasm_wasi.cz` | Wasm32 / WASI | Impor host `env` & `wasi_snapshot_preview1` (`fd_write`) + float `f64`. |
| `examples/ui_counter/` | GUI | Aplikasi counter deklaratif (`main.czi` + `main.cz`). |
| `examples/ui_form/` | GUI | Form input multi-widget dengan binding event & state. |
| `examples/net_diag/` | GUI + CLI | Utilitas diagnostik TCP loopback & hex inspector (`echo_srv.cz`). |
| `examples/serial_monitor/` | GUI | Monitor UART serial desktop. |
| `examples/sci_calc/` | GUI | Kalkulator saintifik & konverter satuan (`sci_math.cz` + `test_cli.cz`). |
| `examples/notes_app/` | GUI | Dogfood catatan & inventaris: `std.result`, `std.vec`, `std.map`, `std.dialog`, `std.fs`, `test_cli.cz`. |
