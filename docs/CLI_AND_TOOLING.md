# Referensi CLI, `cz.toml`, Package Manager, Debugging & Diagnostik

Seluruh subperintah dijalankan melalui satu biner compiler mandiri **`cz`** (`cz.exe` di Windows).

---

## 1. Subperintah CLI

```text
cz init [dir]
cz build [file.cz|file.czi|cz.toml] [opsi build]
cz run [file.cz|file.czi|cz.toml] [opsi build]
cz preview [file.czi|file.cz|cz.toml] [--headless-test]
cz design [file.czi|file.cz|cz.toml] [--headless-test]
cz emit-asm [file.cz|file.czi|cz.toml] [--target=...] [--asm=auto|nasm|ml64] [--opt=0|1] [--out=<path>]
cz fmt [file.cz|file.czi|dir] [--check]
cz lsp [--self-test]
cz pkg <list|add <nama> (<path>|--git=<url> [--ref=<ref>])|fetch <nama> --registry=<url_atau_dir>|lock|verify> [--manifest=cz.toml]
cz test [dir] [--opt=0|1]
cz --help | -h | help
cz --version | -v
```

## 2. Flag Build & Run

| Flag | Default | Keterangan |
| :--- | :--- | :--- |
| `--target=<t>` | `win-x64` | Target: `win-x64`, `win-x86`, `win-arm64`, `linux-x64`, `linux-x86`, `linux-arm64`, `wasm32`. |
| `--direct` / `--asm=direct` | aktif | Emit binary langsung dari IR tanpa assembler/linker eksternal. |
| `--asm=auto\|nasm\|ml64` | `direct` | Pilih backend eksternal assembly (khusus Windows/Linux x64/arm64). |
| `--mode=cli\|gui` | otomatis | Otomatis `gui` bila ada `use ui`, selain itu `cli`. |
| `--ui=wire\|cairo\|auto` | `wire` | Khusus Linux GUI: protokol wire X11 zero-dep, Cairo anti-alias, atau auto-fallback. |
| `--opt=0\|1` | `1` | `1` mengaktifkan constant folding, dead-code elimination, *tree-shaking* (`ir_shake_unused`), dan register allocator linear-scan. |
| `--aslr` | nonaktif | Mengaktifkan ASLR relokasi pada `win-x86` (`PE32`). |
| `-g` / `--debug` | nonaktif | Pada `win-x64`: menyisipkan direktori CodeView `RSDS` dan menulis file **PDB v7.0 (MSF 7.00)** ber-GUID identik. |
| `--no-rsrc` | nonaktif | Melewati `.rsrc` (Windows) & `.desktop`/`.svg` (Linux); mengembalikan ukuran CLI minimal (`<= 2,048 B`). |
| `--app-name=<nama>` | dari judul/`cz.toml` | Menentukan `ProductName`/`FileDescription` (`VS_VERSIONINFO`), manifest, dan `.desktop`. |
| `--app-version=<x.y.z.w>` | `7.4.0.0` | Mengisi `VS_FIXEDFILEINFO` dan string `FileVersion`/`ProductVersion`. |
| `--company=<nama>` | `Cz-lang` | Mengisi `CompanyName` pada `VS_VERSIONINFO`. |
| `--icon=<file.ico>` | ikon `"CZ"` | Memuat `.ico` Windows kustom (single/multi-image, entri terbesar). File hilang/korup gagal dengan `error[CZ076]`. |
| `--out=<path>` | turunan nama | Path output file biner / `.wasm` / `.asm`. |
| `--headless-test` | nonaktif | Khusus `preview` / `design`: jalankan event & round-trip tanpa membuka window fisik. |

## 3. Konfigurasi Proyek `cz.toml`

`cz build`, `cz run`, `cz preview`, dan `cz design` otomatis membaca `cz.toml` jika ada (flag CLI selalu mengungguli nilai `cz.toml`):

```toml
entry = "main.cz"
target = "win-x64"
mode = "gui"
opt = 1
out = "dist/my_app.exe"

# Metadata & ikon aplikasi (v7.2.0+)
name = "Catatan & Inventaris"
version = "1.0.0.0"
company = "Acme Labs"
icon = "assets/app.ico"
rsrc = true          # set false untuk melewati .rsrc / .desktop / .svg

[dependencies]
utils = "./vendor/utils"
```

## 4. Package Manager (`cz pkg`)

- **Dependensi lokal**:
  ```powershell
  cz pkg add mylib ../libs/mylib
  cz pkg list
  cz pkg lock
  cz pkg verify
  ```
- **Dependensi Git** (commit SHA dipin ke `cz.lock` sebagai `|git:<url>@<sha>`):
  ```powershell
  cz pkg add mylib --git=https://github.com/user/repo.git --ref=v1.0.0
  cz pkg lock
  cz pkg verify
  ```
- **Registry HTTP/HTTPS** (mendukung resolusi DNS IPv4/IPv6 via `getaddrinfo`, *chunked* HTTP, serta `https://` via `curl` tanpa shell):
  ```powershell
  cz pkg fetch greet --registry=https://registry.contoh.local/cz
  cz pkg lock
  cz pkg verify
  ```
- Flag tambahan: `--manifest=cz.toml`, `--lock=cz.lock`, `--cache=.cz_cache`.
- Seluruh paket diverifikasi dengan **SHA-256 (FIPS 180-4)** murni; nama paket dan path relatif divalidasi ketat terhadap path traversal.

## 5. Matriks Target Kompilasi (`7` Target)

| Target | Format | Entry / Zero-CRT | GUI `*.czi` | Debug Info |
| :--- | :--- | :--- | :--- | :--- |
| `win-x64` | PE64 (`0x8664`) | `ExitProcess` (ASLR/NX) | GDI+ + `.rsrc` + `WM_SETICON` | `-g` → **CodeView `RSDS` + PDB v7.0** + `<out>.cz.map` |
| `win-x86` | PE32 (`0x014C`) | `ExitProcess` (`--aslr` opt-in) | GDI+ + `.rsrc` + `WM_SETICON` | `<out>.cz.map` |
| `win-arm64` | PE64 (`0xAA64`) | `ExitProcess` (header/IAT/.rsrc tervalidasi) | Belum (`CZ055`) | — |
| `linux-x64` | ELF64 (`EM_X86_64`) | `SYS_exit(60)` | Wire X11 / Cairo / Auto + `_NET_WM_ICON` | `.symtab` + DWARF v4 `.debug_line` |
| `linux-x86` | ELF32 (`EM_386`) | `int 0x80` `SYS_exit(1)` | Wire X11 / Cairo / Auto + `_NET_WM_ICON` | `.symtab` + DWARF v4 `.debug_line` |
| `linux-arm64` | ELF64 (`EM_AARCH64`) | `SYS_exit(93)` | Wire X11 / Cairo / Auto + `_NET_WM_ICON` | `.symtab` + DWARF v4 `.debug_line` |
| `wasm32` | WebAssembly | Ekspor / WASI | — | — |

## 6. Ekstensi VS Code & LSP (`editors/vscode/`)

- `cz lsp` mengimplementasikan server **JSON-RPC stdio** dengan kapabilitas: `publishDiagnostics`, `completion`, `hover`, `definition`, `rename`, dan `documentSymbol`.
- Uji protokol LSP cepat: `cz lsp --self-test`.
- Ekstensi VS Code di [`editors/vscode/`](../editors/vscode/) berjalan **zero-`npm`-dependency** (cukup salin/link folder ke direktori ekstensi VS Code; atur `cz.compilerPath` bila `cz` tidak berada di `PATH`).
- Perintah editor: `Cz-lang: Run Current File`, `Build Current File`, `Format Current File`, `Live Preview`, `Open Form Designer`, dan `Restart Language Server`.

## 7. Referensi Kode Diagnostik (`CZxxx`)

| Kode | Jenis | Arti Utama |
| :--- | :--- | :--- |
| `CZ005` | error | Literal float tidak valid. |
| `CZ010` | error | Kesalahan sintaks parser (`*.cz` / `*.czi`). |
| `CZ012` | error | Ekspresi tidak valid atau inisialisasi `const` bukan literal konstan. |
| `CZ014` | error | Direktif `#if` tidak ditutup dengan `#endif`. |
| `CZ020`–`CZ023` | error | Kesalahan semantik (duplikasi simbol `CZ022`, ketidakcocokan tipe `CZ021`, dsb.). |
| `CZ024` | error | Argumen bernama tidak valid. |
| `CZ027` | error | Tipe tidak dikenal, `void` ilegal pada field/array/slice, atau argumen generik `Option<T>`/`Result<T, E>` salah. |
| `CZ028` | error | Integer melampaui 64-bit atau panjang array di luar `1..1048576`. |
| `CZ029` | error | Operator tidak cocok dengan tipe operand (`!`, `&&`, `||`, `~`, `[]`, float). |
| `CZ031` | error | Dereferensi non-pointer atau `&` pada non-lvalue. |
| `CZ034` | error | Program CLI tidak memiliki `fn main()` (atau `cz preview` tanpa `*.czi`/`use ui`/`fn main()`). |
| `CZ040` | error | Modul atau file `*.czi` yang di-import tidak ditemukan. |
| `CZ050` | error | Target atau fitur `emit-asm` belum didukung untuk target yang dipilih. |
| `CZ055` | error | Batasan backend tertentu (mis. GUI pada `win-arm64` atau indeks extern `wasm32` tidak valid). |
| `CZ070` | error | Error I/O input, manifest, paket `cz pkg` (hash mismatch/traversal/git gagal). |
| `CZ072` | error | Subperintah atau flag CLI tidak dikenal / argumen kurang. |
| `CZ073`–`CZ075` | error | Toolchain eksternal tidak ditemukan atau gagal merakit/linking (hanya mode non-`--direct`). |
| `CZ076` | error | Gagal menulis output biner, atau file `--icon=` hilang / format `.ico` rusak. |
| `CZ100` | warn | Variabel lokal tidak pernah digunakan (awali nama dengan `_` untuk menekan peringatan). |
| `CZ101` | warn | Kode tidak akan pernah dieksekusi (*unreachable* setelah `return`/`break`/`continue`). |
| `CZ103` | warn | Variabel menutupi (*shadowing*) deklarasi di scope luar. |
| `CZ104` | warn | Kontrol interaktif (`button`, dll.) di `*.czi` belum memiliki handler `on`. |
| `CZ105` | warn | File GUI (`use ui`) mendefinisikan `fn main()` — akan melewati `cz_ui_run()` pada mode `--direct`. |
