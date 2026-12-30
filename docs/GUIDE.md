# Panduan Praktis Cz-lang (`v7.4.0`)

Panduan ringkas untuk mulai menulis, menguji, dan mendistribusikan aplikasi **Cz-lang** (`*.cz` untuk logika, `*.czi` untuk antarmuka deklaratif).

## 1. Mulai Cepat

```powershell
# Inisialisasi proyek baru (cz.toml + main.cz)
cz init my_app
cd my_app
cz run

# Jalankan tanpa compile (live preview CLI atau UI *.czi dengan hot-reload)
cz preview examples/hello.cz
cz preview examples/ui_form/main.cz

# Visual Form Designer dua arah (Ctrl+S menyimpan kembali ke *.czi)
cz design examples/ui_form/main.czi
```

## 2. Intisari Bahasa (`*.cz`)

- **Variabel & konstanta**: `let` (immutabel), `var` (mutabel), `const` (compile-time), `state` (global / reaktif UI).
- **Tipe primitif**: `i8 i16 i32 i64 isize u8 u16 u32 u64 usize f32 f64 bool str ptr void *T [N]T []T ?T`.
- **Struktur data**: `struct`, `packed struct`, `enum`, `match` (diperiksa exhaustive oleh `sema`).
- **Resource cleanup**: `defer` dieksekusi dalam urutan **LIFO** saat keluar scope, `return`, `break`, atau `continue`.
- **Generik, trait & async**:
  ```cz
  struct Box<T> { value: T }
  fn pick<T>(a: T, b: T) -> T { return a }
  trait Scorer { fn score(self: *Item) -> i64 }
  async fn dbl(x: i64) -> i64 { return x + x }
  ```
- **Error & koleksi zero-malloc**: lihat `std.result`, `std.vec`, `std.map`, `std.arena`, dan `std.strbuf`.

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

## 3. Antarmuka Deklaratif (`*.czi`)

File `*.czi` hanya mendefinisikan pohon widget (tanpa logika imperatif): `window`, `column`, `row`, `label`, `button`, `input`, `textarea`, `checkbox`, `progress`, `slider`, `tab`, dan `list`.

```powershell
# Windows (native GDI+ anti-alias, Win 7–11)
cz build examples/ui_form/main.cz --out=app.exe

# Linux: default wire X11 zero-dependency (phnum=3), atau opt-in Cairo anti-alias
cz build examples/ui_form/main.cz --target=linux-x64   --ui=wire  --out=app_wire.elf
cz build examples/ui_form/main.cz --target=linux-x64   --ui=cairo --out=app_cairo.elf
cz build examples/ui_form/main.cz --target=linux-x86   --ui=auto  --out=app_x86.elf
cz build examples/ui_form/main.cz --target=linux-arm64 --ui=cairo --out=app_a64.elf
```

## 4. Peta Modul Standar (`std/*.cz` — 43 Modul, Embedded)

| Kategori | Modul |
| :--- | :--- |
| Inti & Koleksi | `sys`, `mem`, `arena`, `strbuf`, `fmt`, `math`, `time`, `fs`, `encoding`, **`result`**, **`vec`**, **`map`** |
| UI & Data | `ui`, `json`, `sqlite`, `barcode`, `matrix2d` |
| Jaringan & Web | `net`, `http`, `tls`, `ws`, `mqtt` |
| Kriptografi & Web3 | `csprng`, `crypto`, `aead`, `x25519`, `ed25519`, `secp256k1`, `pqc`, `u256`, `wallet`, `web3` |
| Hardware & IoT | `device`, `serial`, `gpio`, `i2c`, `spi`, `usb`, `bt`, `wifi`, `camera`, `printer`, `biometric` |

Seluruh modul di-*tree-shake* saat build sehingga biner `hello.cz` tetap `~2 KB`.

## 5. Target Kompilasi (`--target=...`)

| Target | Format | Backend `--direct` | GUI `*.czi` |
| :--- | :--- | :--- | :--- |
| `win-x64` | PE64 (`0x8664`) | Ya (ASLR/NX) | GDI+ |
| `win-x86` | PE32 (`0x014C`) | Ya (opt-in `--aslr` + `.cz.map`) | GDI+ |
| `win-arm64` | PE64 (`0xAA64`) | Ya (header/IAT tervalidasi) | Belum (`CZ055`) |
| `linux-x64` | ELF64 (`EM_X86_64`) | Ya (`.symtab`) | Wire X11 / Cairo / Auto |
| `linux-x86` | ELF32 (`EM_386`) | Ya (`.symtab`) | Wire X11 / Cairo / Auto |
| `linux-arm64` | ELF64 (`EM_AARCH64`) | Ya | Wire X11 / Cairo / Auto |
| `wasm32` | WebAssembly | Ya | — |

## 6. Tooling & Editor

- **Formatter**: `cz fmt [file|dir] [--check]`
- **Package manager lokal (SHA-256)**: `cz pkg <list|add <nama> <path>|lock|verify>`
- **Language Server**: `cz lsp [--self-test]` (`publishDiagnostics`, `completion`, `hover`, `definition`, `rename`, `documentSymbol`).
- **Ekstensi VS Code**: folder [`editors/vscode/`](../editors/vscode/) adalah klien LSP *zero-`npm`-dependency* (atur `cz.compilerPath` bila `cz` tidak di `PATH`).
- **Golden test**: `cz test tests/golden`.
- **Debug address**: file `<out>.cz.map` (PE64/PE32) dan seksi `.symtab`/`.debug_line` DWARF v4 (ELF64/ELF32).
- **Metadata & ikon aplikasi**: otomatis tertanam (Windows `.rsrc` icon/version/manifest + Linux `_NET_WM_ICON`/`.desktop`/`.svg`); dapat dikustomisasi lewat `--app-name=`, `--app-version=`, `--company=`, `--icon=file.ico`, atau dimatikan lewat `--no-rsrc` (CLI kembali `2 KB`). Di `cz.toml`: `name`, `version`, `company`, `icon`, `rsrc = false`.
- **Gaya title bar & tombol window (`*.czi`)**: properti `style` (`"normal"`, `"fixed_dialog"`/`"fixed"`, `"dialog"`, `"resize_dialog"`, `"tool"`/`"toolbox"`, `"frameless"`) serta override `resize`, `minimize`, `maximize`, `close`, dan `topmost` (`true`/`false`). Contoh: `window Tool(title: "Inspector", width: 300, height: 400, style: "tool", close: false, topmost: true)`.
