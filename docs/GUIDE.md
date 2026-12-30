# Panduan Mulai Cepat Cz-lang (`v7.4.0`)

Panduan ringkas untuk mulai menulis, menjalankan, men-debug, dan mendistribusikan aplikasi **Cz-lang** (`*.cz` untuk logika, `*.czi` untuk antarmuka deklaratif).

> Untuk dokumentasi lengkap per topik, lihat indeks wiki di [docs/README.md](README.md).

## 1. Instalasi & Build Compiler

Cz-lang hadir sebagai **1 file biner mandiri (`cz.exe` / `cz`)** yang sudah menanam seluruh **45 modul `std/*.cz`**, backend mesin `--direct` lintas 7 target, Live Preview, Form Designer, formatter, package manager, dan LSP server — tanpa perlu memasang NASM, MSVC, Zig, atau LLVM untuk mengompilasi program pengguna.

Jika ingin membangun compiler dari source code:

```powershell
# Windows (pilih Zig atau MSVC BuildTools)
.\build.ps1 -Compiler zig -Test
.\build.ps1 -Compiler msvc -Test

# Jalankan CI gate lengkap (hygiene + Zig + MSVC + GCC -Werror + ASan/LSan/UBSan + fuzz)
.\tests\verify_ci.ps1
```

Hasil build utama berada di `build/cz.exe`.

## 2. Proyek Pertama (`cz init` & `cz run`)

```powershell
cz init my_app
cd my_app
cz run
```

`cz init` membuat `cz.toml` dan `main.cz`. Contoh program minimal (`examples/hello.cz`):

```cz
use std.sys

fn main() -> u32 {
    sys.println("Halo dari Cz-lang!")
    return 0
}
```

Untuk biner CLI paling kecil (`<= 2,048 B` di Windows), tambahkan `--no-rsrc`:

```powershell
cz build examples/hello.cz --no-rsrc --out=build/hello.exe
```

## 3. Intisari Bahasa (`*.cz`)

- **Variabel & konstanta**: `let` (immutabel), `var` (mutabel), `const` (compile-time), `state` (global / reaktif UI).
- **Tipe primitif & komposit**: `i8 i16 i32 i64 isize u8 u16 u32 u64 usize f32 f64 bool str ptr void *T [N]T []T ?T Result<T, E> Option<T>`.
- **Struktur data**: `struct`, `packed struct`, `enum`, `match` (diperiksa *exhaustive* oleh `sema`).
- **Cleanup deterministik**: `defer` dieksekusi dalam urutan **LIFO** saat keluar scope, `return`, `break`, atau `continue`.
- **Tidak ada GC**: memori dikelola via stack, `std.arena`, `sys_alloc`/`sys_free_sized`, dan `defer`.
- **Fitur lanjutan**: generik `<T>`, `trait`/`impl`, `async`/`await`, *named arguments*, dan kompilasi kondisional `#if target.os == "windows"` / `"linux"`.

```cz
use std.sys
use std.result
use std.vec
use std.map

fn main() -> i32 {
    defer sys.println("cleanup LIFO")

    var buf: [4]i64 = [0; 4]
    var v = vec_i64_init(&buf[0], 4)
    vec_i64_push(&v, 42)

    var slots: [8]MapStrEntry = [MapStrEntry { hash: 0, key: "", val: 0, tag: 0 }; 8]
    var m = map_str_init(&slots[0], 8)
    map_str_set(&m, "answer", vec_i64_get_or(&v, 0, 0))

    let r = res_ok_i64(map_str_get_or(&m, "answer", -1))
    sys.println("value={res_unwrap_or_i64(r, 0)}")
    return 0
}
```

Selengkapnya: [LANGUAGE.md](LANGUAGE.md).

## 4. Aplikasi GUI Pertama (`*.czi` + `*.cz`)

File `*.czi` mendefinisikan tampilan secara murni deklaratif (13 widget: `window`, `column`, `row`, `label`, `button`, `input`, `textarea`, `checkbox`, `progress`, `slider`, `tab`, `list`, `table`).

```czi
// app.czi
window ToolWin(title: "Catatan Cepat", width: 420, height: 260, style: "fixed_dialog", maximize: false) {
    column(padding: 14, gap: 8) {
        label(id: lblInfo, text: "Siap digunakan", size: 16, bold: true)
        input(id: txtNote, text: "", placeholder: "Tulis sesuatu...")
        button(id: btnApply, text: "Terapkan")
    }
}
```

```cz
// app.cz (JANGAN definisikan fn main() di file GUI — akan memicu warn[CZ105])
use ui "app.czi"

on ToolWin.btnApply.click {
    ToolWin.lblInfo.text = ToolWin.txtNote.text
}
```

```powershell
# Coba langsung tanpa compile ke .exe (auto hot-reload / F5)
cz preview app.cz

# Edit visual dua arah (drag & drop, inspector, Undo, Ctrl+S -> *.czi)
cz design app.czi

# Compile standalone dengan ikon title bar & manifest otomatis
cz build app.cz --out=build/app.exe
cz build app.cz --target=linux-x64 --ui=cairo --out=build/app.elf
```

> **Tip penting:** Pada file `*.cz` yang memakai `use ui "..."`, **jangan** menambahkan `fn main()` karena pada mode `--direct` fungsi `main()` akan melewati `cz_ui_run()` sehingga jendela tidak muncul (compiler mengeluarkan `warn[CZ105]`).

Selengkapnya: [UI_AND_CZI.md](UI_AND_CZI.md).

## 5. Alur Kerja Harian & Tooling

| Kebutuhan | Perintah |
| :--- | :--- |
| Format kode otomatis | `cz fmt src/ --check` atau `cz fmt app.cz` |
| Tambah dependensi lokal / git | `cz pkg add mylib path/to/lib` atau `cz pkg add mylib --git=<url> [--ref=<ref>]` |
| Ambil dari registry HTTP/HTTPS | `cz pkg fetch greet --registry=https://host/reg` |
| Kunci & verifikasi SHA-256 | `cz pkg lock` lalu `cz pkg verify` |
| Build debug Windows (PDB v7.0) | `cz build app.cz -g --out=build/app.exe` |
| Kustomisasi ikon & metadata exe | `cz build app.cz --app-name="Demo" --app-version=1.2.0.0 --company="Acme" --icon=app.ico` |
| Uji golden test suite | `cz test tests/golden` |
| Ekstensi VS Code + LSP | Pasang dari folder [`editors/vscode/`](../editors/vscode/) |

Selengkapnya: [CLI_AND_TOOLING.md](CLI_AND_TOOLING.md), [STDLIB.md](STDLIB.md), dan [ARCHITECTURE_AND_FFI.md](ARCHITECTURE_AND_FFI.md).

## 6. Aplikasi Contoh untuk Dipelajari

- **Utilitas harian nyata**: `examples/notes_app/` (`std.result`, `std.vec`, `std.map`, `std.dialog`, `std.fs`) dan `examples/sci_calc/` (kalkulator saintifik + konverter satuan).
- **Jaringan & protokol**: `examples/http_client.cz`, `examples/http_server.cz`, `examples/net_diag/`.
- **Kriptografi, QR/Barcode & Web3**: `examples/crypto_barcode_demo.cz`, `examples/web3_demo.cz`.
- **IoT & WebAssembly**: `examples/serial_reader.cz`, `examples/serial_monitor/`, `examples/iot_gateway.cz`, `examples/wasm_contract.cz`, `examples/wasm_wasi.cz`.
