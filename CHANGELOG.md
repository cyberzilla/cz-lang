# Changelog — Cz-lang

## [7.4.0] - 2026-12-30

Rilis **Cz-lang v7.4.0 — Gaya Title Bar, Jenis Window & Kontrol Tombol Min/Max/Close (Windows & Linux)**:
- **Sumber tunggal `CZ_WF_*` di `src/common/ui_theme.h`**: mendukung properti deklaratif `window(...)` di `*.czi`:
  - `style`: `"normal"`, `"fixed"`/`"fixed_dialog"`, `"dialog"`, `"resize_dialog"`/`"sizable_dialog"`, `"tool"`/`"toolbox"`, `"frameless"`/`"none"`.
  - Override boolean per tombol & perilaku: `resize`, `minimize`, `maximize`, `close`, `topmost`.
- **Windows** (`direct_pe64.c`, `direct_pe32.c`, `pal/win/cz_ui_win.c`, `emit_x64_win.c`, `src/driver/preview.c`): memetakan gaya ke `WS_CAPTION`/`WS_SYSMENU`/`WS_THICKFRAME`/`WS_MINIMIZEBOX`/`WS_MAXIMIZEBOX`/`WS_POPUP`, `WS_EX_DLGMODALFRAME`, `WS_EX_TOOLWINDOW`, `WS_EX_TOPMOST`, `AdjustWindowRectEx`, `CS_NOCLOSE`, `EnableMenuItem(SC_CLOSE, MF_GRAYED)`, serta guard `WM_CLOSE`. Field `pad1` pada `CzUiWindowDesc` diubah menjadi `win_flags` tanpa mengubah ABI (`sizeof == 48 B`).
- **Linux** (`src/driver/ui_cairo_linux.h`, `src/driver/preview_linux.c`, `direct_elf_x64_cairo.c`, `direct_elf_x86_cairo.c`, `direct_elf_arm64_cairo.c`): mengirim `_MOTIF_WM_HINTS`, `WM_NORMAL_HINTS` (min=max saat `resize: false`), `_NET_WM_WINDOW_TYPE` (`DIALOG`/`UTILITY`), `_NET_WM_STATE_ABOVE` (saat `topmost: true`), serta mengabaikan `WM_DELETE_WINDOW` saat `close: false`.

## [7.3.1] - 2026-12-30

Rilis perbaikan **Cz-lang v7.3.1 — Ikon Title Bar & Taskbar (Windows & Linux)**:
- **Windows (`direct_pe64.c`, `direct_pe32.c`, `pal/win/cz_ui_win.c`, `src/driver/preview.c`, `src/driver/design.c`)**: memasang `wc.hIcon` (32×32), `wc.hIconSm` (16×16), serta `WM_SETICON` (`ICON_BIG` & `ICON_SMALL`) langsung dari resource `RT_GROUP_ICON` id `1` (`LoadImageA`/`LoadImageW`), dengan fallback `CreateDIBSection` + `CreateIconIndirect` badge biru safir `"CZ"` untuk `cz_ui_win.c` (saat tanpa `.rsrc`), `cz preview`, dan `cz design`.
- **Linux (`src/driver/ui_cairo_linux.h`, `src/driver/preview_linux.c`, `src/driver/design.c`)**: menambahkan `cz_cairo_set_window_icon()` (`XChangeProperty(_NET_WM_ICON, CARDINAL, 32)` dengan `unsigned long` ABI-safe LP64/ILP32) serta pengiriman raw X11 `ChangeProperty(_NET_WM_ICON)` pada `cz preview` (Cairo & wire) dan `cz design` (Cairo & wire).

## [7.3.0] - 2026-12-30

Rilis **Cz-lang v7.3.0 — Daily-Driver Upgrade (`cz pkg` DNS/HTTPS/git, PE64 CodeView/PDB v7.0, `std/sched.cz`, Widget `table` & Paritas UI Inline)**:

### Package Manager & Validasi Ikon (`src/driver/pkg.c`, `src/backend/direct_rsrc.{h,c}`, `src/driver/build.c`)
- **Resolusi DNS (`getaddrinfo` IPv4/IPv6)** pada `cz pkg fetch http://...` (sebelumnya hanya literal IPv4 `inet_pton`).
- **Dukungan `https://`** pada `cz pkg fetch` via subprocess `curl` tanpa shell (`CreateProcessA` / `fork+execvp`).
- **Dependensi Git** (`cz pkg add <nama> --git=<url> [--ref=<branch|tag|sha>]`) dengan pin commit SHA di `cz.lock` (`git:<url>@<sha>`) serta validasi ketat `--icon=` korup (`error[CZ076]`).

### Debug Info Windows Native (`src/backend/direct_pdb.{h,c}`, `src/backend/direct_pe64.c`)
- Menambah flag **`-g` / `--debug`** yang menyisipkan direktori debug **`IMAGE_DEBUG_TYPE_CODEVIEW` (`RSDS`)** di PE64 dan menghasilkan file **PDB v7.0 (MSF 7.00)** ber-GUID cocok dengan simbol fungsi (`S_PUB32`), string table, file checksum, section header, dan mapping baris C13 (`DEBUG_S_LINES`).

### Scheduler Kooperatif (`std/sched.cz` — 45 modul tertanam)
- Menambah `std/sched.cz` zero-allocation (zero-overhead bila tidak di-import): `SchedLoop`, `SchedTask`, timer (`sched_spawn_after_ms`, `sched_spawn_interval_ms`, `sched_nearest_wait_ms`), readiness I/O (`sched_wait_fd`, `sched_wake_fd`), pembatalan (`sched_cancel`), serta ring channel `SchedChanI64`.

### Widget `table` & Paritas UI Inline
- Menambah widget **`table`** (data grid ber-header dengan baris zebra, seleksi klik/panah, dan scroll) di `pal/win/cz_ui_win.c`, `src/driver/preview.c`, `src/driver/preview_linux.c`, `src/driver/design.c`, `src/backend/direct_buf.c`, `emit_x64_win.c`, `direct_pe64.c`, `direct_pe32.c`, dan emitter Cairo Linux (`x64`/`x86`/`arm64`).
- Paritas keyboard inline: `VK_UP`/`VK_DOWN` pada `list`/`table` terfokus dan `Ctrl+Backspace` (`0x7F`) clear di `direct_pe64.c` & `direct_pe32.c`, serta `table` ikut dalam siklus fokus `Tab`.

## [7.2.0] - 2026-12-30

Rilis **Cz-lang v7.2.0 — Targeted Stdlib Audit Fix (`hex_nibble`), `warn[CZ105]` GUI Guard, Custom App Metadata/Icon (`.ico` & `cz.toml`) & `--no-rsrc`**: hasil audit terarah lintas 44 modul `std/*.cz` dan seluruh contoh `examples/`.

### Temuan & Perbaikan Audit Terarah
- **Tabrakan simbol lintas modul (`std/encoding.cz` vs `std/fmt.cz`)**: `hex_nibble` sebelumnya didefinisikan di kedua modul sehingga mengimpor semua 44 `std/*.cz` sekaligus gagal dengan `error[CZ022]`. Helper huruf besar di [`std/fmt.cz`](std/fmt.cz) diganti namanya menjadi `fmt_hex_nibble`. Setelah diperbaiki, **seluruh 44 modul `std/*.cz` yang diimpor bersama lulus kompilasi (`rc=0`) di keenam target native** (`win-x64`, `win-x86`, `win-arm64`, `linux-x64`, `linux-x86`, `linux-arm64`), 14/14 contoh `win-x64`, dan 2/2 contoh `wasm32`.
- **`warn[CZ105]` di [`src/driver/build.c`](src/driver/build.c)**: compiler kini memperingatkan secara eksplisit jika file GUI (`use ui`) mendefinisikan `fn main()` yang akan melewati `cz_ui_run()` pada mode `--direct`.

### Metadata, Ikon Kustom & `--no-rsrc` (`direct_rsrc.c`, `build.{h,c}`, `main.c`, `ir.h`)
- Menambah flag CLI & key `cz.toml`:
  - **`--no-rsrc`** (`rsrc = false`): melewati seksi `.rsrc` (Win) & `.desktop`/`.svg` (Linux) sehingga biner CLI minimal kembali ke **`2,048 B`**.
  - **`--app-name=<nama>`** (`name = "..."`), **`--app-version=<x.y.z.w>`** (`version = "..."`), **`--company=<nama>`** (`company = "..."`): mengisi `VS_VERSIONINFO` (`dwFileVersionMS/LS` + string), `RT_MANIFEST`, dan `.desktop` Linux.
  - **`--icon=<path.ico>`** (`icon = "..."`): membaca file `.ico` Windows asli (single/multi-image, memilih entri terbesar) langsung ke `RT_ICON`/`RT_GROUP_ICON` tanpa `rc.exe`; mengembalikan `error[CZ076]` jika file tidak ditemukan.
- Menambahkan uji otomatis `v7.2` di `tests/verify_release.ps1` untuk `all_std` (44 modul sekaligus), `warn[CZ105]`, `--no-rsrc` (`2,048 B`), dan metadata/ikon kustom `VS_VERSIONINFO` + `cz.toml`.

### Kebersihan Disk
- Memangkas arsip & folder build rilis lama di `dist/` (menyimpan rilis terbaru `v7.2.0` saja, menghemat ~120 MB).

## [7.1.0] - 2026-12-30

Rilis **Cz-lang v7.1.0 — Default App Icon, Manifest & Version Info (Windows `.rsrc` + Linux `_NET_WM_ICON` / `.desktop` / `.svg`)**: setiap aplikasi hasil kompilasi `--direct` kini otomatis menyertakan identitas aplikasi, manifest modern, dan ikon default **Cz-lang** biru safir `"CZ"` tanpa tool eksternal (`rc.exe`).

### Windows PE `.rsrc` Otomatis ([`src/backend/direct_rsrc.{h,c}`](src/backend/direct_rsrc.h))
- Terpasang di ketiga emitter PE: `direct_pe64.c` (`win-x64`), `direct_pe32.c` (`win-x86`), dan `direct_pe_arm64.c` (`win-arm64`).
- **`RT_ICON` (3) + `RT_GROUP_ICON` (14)**: ikon 32×32 32-bpp ARGB rounded-badge gradien `#2563EB → #0F172A` dengan glyph `"CZ"` putih tajam.
- **`RT_VERSION` (16)**: `VS_VERSIONINFO` (`CompanyName=Cz-lang`, `ProductName`/`FileDescription` otomatis dari `window(title: ...)` atau basename file sumber, `FileVersion=7.1.0.0`, `Comments`).
- **`RT_MANIFEST` (24)**: `requestedExecutionLevel=asInvoker`, Common Controls v6, `dpiAware=true/PM` + `dpiAwareness=PerMonitorV2`, dan kompatibilitas OS Windows 7–11 (XML-escaped aman untuk judul bertanda `&`, `<`, `>`, `"`).

### Linux X11 `_NET_WM_ICON` & Freedesktop Metadata
- **`_NET_WM_ICON` (`CARDINAL` 32×32 ARGB)**: dikirim via `XChangeProperty` pada ketiga emitter Cairo (`linux-x64`, `linux-x86`, `linux-arm64`) memakai generator piksel `cz_icon_fill_argb32()` yang sama dengan Windows.
- **Metadata Freedesktop otomatis** ([`src/driver/build.c`](src/driver/build.c)): setiap build GUI Linux (`ir.ui_doc != NULL`) otomatis menghasilkan `<out>.desktop` dan `<out>.svg` di samping biner ELF untuk launcher/panel desktop Linux.

## [7.0.0] - 2026-12-30

Rilis **Cz-lang v7.0.0 — Scroll, Native OS Dialogs (`std/dialog.cz`), PE `--direct` `Tab` Focus, ELF32 DWARF v4 `.debug_line`, Real `notes_app` Dogfood & Bundled VS Code Extension**: menuntaskan seluruh item lokal dalam roadmap `v6.4 → v7.0`.

### `v6.4.0` — UI Desktop Dewasa (`pal/win/cz_ui_win.c`, `std/dialog.cz`, `direct_pe64.c`, `direct_pe32.c`)
- **Scroll & Scrollbar** di `pal/win/cz_ui_win.c`: `WM_MOUSEWHEEL` + auto-scroll pada navigasi panah `Up`/`Down` serta thumb scrollbar visual untuk `list` dan `textarea`.
- **[`std/dialog.cz`](std/dialog.cz)** (43 → **44 modul embedded**): `dlg_msgbox`, `dlg_info`, `dlg_confirm`, `dlg_open_file`, `dlg_save_file` memakai Win32 UTF-16 `MessageBoxW` + `comdlg32.dll` (`GetOpenFileNameW`/`GetSaveFileNameW`, layout `OPENFILENAMEW` terverifikasi `152B` 64-bit / `88B` 32-bit), dengan fallback stdout bersih di Linux.
- **Paritas `VK_TAB` di `--direct` Win32/Win64** (`direct_pe64.c`, `direct_pe32.c`): focus cycling across `input`/`textarea`/`list` dan mengabaikan control char `\t` di `WM_CHAR`.

### `v6.5.0` — DWARF v4 `.debug_line` Penuh di Seluruh ELF (`direct_elf_x86.c`)
- Menambahkan seksi `.debug_abbrev`, `.debug_info`, dan `.debug_line` (DWARF v4 32-bit addr) pada `linux-x86` sehingga kini **seluruh 3 target Linux (`x64`, `x86`, `arm64`)** memiliki pemetaan baris sumber yang valid di `readelf --debug-dump=decodedline` & GDB.

### `v6.6.0` — Aplikasi Nyata Dogfooding ([`examples/notes_app/`](examples/notes_app/))
- `main.czi` + `main.cz` + `test_cli.cz`: aplikasi **Cz Notes & Inventory** di atas `std.result`, `std.vec`, `std.map`, `std.strbuf`, `std.dialog`, dan `std.fs` (simpan/cari/hapus SKU, riwayat aksi, ekspor file, validasi input angka bulat).
- **Bug nyata #1 (dogfooding `notes_app`)**: `std/result.cz` sebelumnya mendefinisikan `struct Result<T, E>` dan `struct Option<T>` duplikat yang membayangi tipe built-in (`Ok`/`Err`/`Some`/`None`); telah dihapus (disisakan `ResultI64`, `OptionI64`, `ResultPtr`).
- **Bug nyata #2 (uji buka GUI `notes_app`)**: adanya `fn main() -> i32 { return 0 }` di file aplikasi GUI membuat `_start` di `--direct` (`direct_pe64.c`/`direct_pe32.c`/`direct_elf_*.c`) memanggil `main()` lalu langsung keluar (`exit_code=0`) tanpa pernah memanggil `cz_ui_run()`. `fn main()` telah dihapus dari `examples/notes_app/main.cz` (sesuai konvensi `examples/ui_form/main.cz`) dan uji `verify_release.ps1` diperketat untuk memastikan jendela `Cz Notes & Inventory (v7.0)` benar-benar hidup & ter-render di kelima target native (`win-x64`, `win-x86`, `linux-x64`, `linux-x86`, `linux-arm64`).

### `v7.0.0` — Distribusi Terpadu
- Bundling ekstensi VS Code (`editors/vscode/`) langsung ke dalam arsip rilis Windows & Linux (`package_release.ps1`, `package_linux.ps1`).
- Penyelarasan versi `7.0.0` di `src/main.c`, `src/driver/lsp.c`, `editors/vscode/package.json`, `README.md`, dan `docs/GUIDE.md`.

### Catatan Batasan Eksternal (Tetap Jujur)
- Fitur yang membutuhkan integrasi skala besar / hardware di luar mesin lokal tetap berada di roadmap berikutnya: eksekusi live `win-arm64`, widget `table`/grid & `async` event-loop scheduler penuh, `cz pkg` berbasis URL/git registry, target macOS (Mach-O), CodeView/PDB native Windows, VM Windows 7 / hardware x86 32-bit / perangkat USB-IoT fisik, dan `git push` (remote belum dikonfigurasi).

## [6.3.0] - 2026-12-30

Rilis **Cz-lang v6.3.0 — Desktop Keyboard Navigation, Clipboard & Linux Cairo `Tab` Focus**: meningkatkan kenyamanan interaksi keyboard harian di Windows (`cz_ui_win.c`, `cz preview`) dan Linux Cairo (`x64`/`x86`/`arm64`).

### Windows Native UI & Live Preview (`pal/win/cz_ui_win.c`, `src/driver/preview.c`)
- **`Tab` / `Shift+Tab` focus traversal** ke seluruh kontrol interaktif (`button`, `input`, `checkbox`, `slider`, `textarea`, `tab`, `list`) dengan **focus ring 2px warna aksen** GDI+ pada kontrol terfokus.
- **Aktivasi keyboard**: `Enter`/`Space` menekan `button` atau toggle `checkbox`, `Left`/`Right` menggeser `slider` (`±5%`) atau berpindah `tab`, dan `Up`/`Down` memilih item `list`.
- **Clipboard zero-CRT & clear field**: `Ctrl+C` (copy UTF-8→UTF-16), `Ctrl+X` (cut), `Ctrl+V` (paste UTF-16→UTF-8, newline dibersihkan otomatis pada single-line `input`), serta `Ctrl+Backspace` untuk mengosongkan input/textarea.

### Linux Cairo Anti-Alias UI (`direct_elf_{x64,x86,arm64}_cairo.c`)
- Memindahkan pembacaan `XLookupString` ke sebelum cek `focus < 0` dan menambahkan **`Tab` (`XK_Tab = 0xFF09`) focus cycling** melintasi seluruh kontrol `input`/`textarea`/`list` (wrap-around + repaint border aksen) di `linux-x64`, `linux-x86`, dan `linux-arm64`.
- Terverifikasi live di WSLg `X0` dengan injeksi `KeyPress` `XK_Tab` pada `ui_form` (border aksen berpindah ke `input` dan redraw anti-alias terjadi di ketiga arsitektur `x64`, `x86`, `arm64`).

## [6.2.0] - 2026-12-30

Rilis **Cz-lang v6.2.0 — Core Collections (`std/result`, `std/vec`, `std/map`), Real VS Code LSP Client & Developer Guide**: memperkuat ergonomi harian agar Cz-lang lebih siap digunakan untuk pengembangan aplikasi nyata.

### Standard Library Inti (`std/*.cz` — 40 → 43 Modul, Embedded)
- **[`std/result.cz`](std/result.cz)**: `Result<T, E>`, `Option<T>`, serta tipe/helper konkret zero-allocation (`ResultI64`, `OptionI64`, `ResultPtr`, `res_ok_*`, `res_err_*`, `res_unwrap_or_*`, `opt_some_i64`, `opt_none_i64`, `opt_unwrap_or_i64`).
- **[`std/vec.cz`](std/vec.cz)**: `VecI64` & `VecU8` berbasis buffer caller/arena dengan bounds-check eksplisit (`init`, `clear`, `is_empty`, `is_full`, `push`, `pop`, `get`, `get_or`, `set`, `swap_remove`, `contains`, `push_bytes`).
- **[`std/map.cz`](std/map.cz)**: `MapU64` & `MapStr` hash map open-addressing FNV-1a + linear probing + tombstone (`init`, `clear`, `set`, `get`, `get_or`, `has`, `del`).
- Meregenerasi `src/driver/embedded_std.h` sehingga ketiga modul langsung tersedia di dalam biner tunggal `cz.exe` (dan tetap di-*tree-shake* saat tidak dipakai).

### Ekstensi VS Code LSP *Zero-`npm`-Dependency* (`editors/vscode/`)
- Meningkatkan [`editors/vscode/extension.js`](editors/vscode/extension.js) dari stub menjadi klien JSON-RPC stdio lengkap untuk `cz lsp` (diagnostics real-time, completion, hover, definition, rename, documentSymbol, dan auto-lifecycle `initialize`/`didOpen`/`didChange`/`didSave`/`shutdown`).
- Memperbarui [`editors/vscode/package.json`](editors/vscode/package.json) ke `6.2.0` dengan setting `cz.compilerPath` serta command `cz.buildFile`, `cz.fmtFile`, dan `cz.restartLsp`.
- Menyelaraskan `serverInfo.version` di `src/driver/lsp.c` ke `6.2.0`.

### Dokumentasi
- Menambahkan panduan praktis lengkap di [`docs/GUIDE.md`](docs/GUIDE.md) (quickstart, intisari bahasa, contoh `defer` + `std.result`/`vec`/`map`, UI `*.czi` wire/cairo/auto, peta 43 modul `std/`, tabel target kompilasi, dan tooling/editor).

### Verifikasi & Batasan
- Menambahkan uji E2E di `tests/verify_release.ps1` untuk `std.result`/`std.vec`/`std.map` + `defer` (LIFO, early return, `break`/`continue`) lintas `win-x64`, `win-x86`, `linux-x64`, `linux-x86`, dan `linux-arm64`, serta uji `Content-Length` stdio JSON-RPC terhadap `cz lsp` dan `node --check editors/vscode/extension.js`.
- DWARF/CodeView debugger penuh, widget UI lanjutan (scroll/clipboard/file dialog/table/HiDPI), macOS, registry paket online, dan validasi hardware fisik tetap berada pada tahap berikutnya.

## [6.1.0] - 2026-12-30

Rilis **Cz-lang v6.1.0 — Full Linux Cairo Anti-Alias UI Parity (`linux-x64` / `linux-x86` / `linux-arm64`)**: melengkapi dukungan `--ui=cairo` dan `--ui=auto` pada seluruh target Linux native dengan verifikasi pixel live di WSLg `X0`, sambil menjaga default `--ui=wire` tetap zero-dependency (`phnum=3`).

### Cairo + X11 Emitter Lintas Arsitektur (`src/backend/direct_cairo_int.h`, `direct_elf_x86_cairo.c`, `direct_elf_arm64_cairo.c`)
- Menyatukan definisi `enum CaSym` dan `enum CaDbl` di `src/backend/direct_cairo_int.h` untuk dipakai bersama oleh `direct_elf_x64_cairo.c`, `direct_elf_x86_cairo.c`, dan `direct_elf_arm64_cairo.c`.
- **`linux-x86` (IA-32 cdecl + x87 FPU, 16B stack alignment)**: mengupgrade dynamic ELF32 phdr (`5 → 7` dengan `PT_PHDR` + `PT_LOAD`), menambahkan stub `dlopen`/`dlsym`, dan memperbaiki overlap frame stack pada `emit_ca32_round_rect` (lokal `double` `bx..r` digeser dari `[ebp-16..-48]` ke `[ebp-24..-56]` agar tidak menimpa saved `edi` di `[ebp-12]`).
- **`linux-arm64` (AAPCS64)**: menambahkan emitter Cairo+X11 dinamis lengkap melalui `dlopen`/`dlsym` dan menghapus penolakan `error[CZ055]` untuk `linux-x86` & `linux-arm64` di `src/driver/build.c`.
- **Verifikasi live WSLg `X0` (semua widget + teks anti-alias terinspeksi visual, `--ui=wire` tetap `phnum=3`)**:
  - `linux-x64`: `ui_form` (`21,792 B`, **709 warna**, `wire` `17,504 B` `phnum=3`), `net_diag` (`31,360 B`, **1,406 warna**), `sci_calc` (`99,320 B`, **969 warna**).
  - `linux-x86` (`qemu-i386` + `libcairo2:i386`): `ui_form` cairo/auto (`21,124 B`, **703 warna**, `wire` `16,932 B` `phnum=3`), `net_diag` (`30,068 B`, **1,392 warna**), `sci_calc` (`82,324 B`, **965 warna**).
  - `linux-arm64` (`qemu-aarch64` + `libcairo2:arm64`): `ui_form` cairo/auto (`21,792 B`, **709 warna**, `wire` `17,504 B` `phnum=3`), `net_diag` (`35,456 B`, **1,406 warna**), `sci_calc` (`99,288 B`, **969 warna**).
- Memperketat assertion Cairo di `tests/verify_release.ps1` menjadi `> 500` warna unik di seluruh 3 arsitektur (`native`, `qemu-i386`, `qemu-aarch64`) mencakup mode `cairo` & `auto`.

### Batasan di Luar Lingkungan Lokal
- Eksekusi live biner `win-arm64`, VM Windows 7 / hardware x86 32-bit / perangkat USB-IoT fisik, endpoint RPC mainnet publik, dan `git push` (remote belum dikonfigurasi) tetap berada di luar lingkungan lokal.

## [6.0.0] - 2026-12-30

Rilis **Cz-lang v6.0.0 — Direct Linux Cairo Anti-Alias UI (`v5.4.0`), `win-arm64` PE64 Emitter & Cross-Module Generics (`Box<T>`/`Pair<A,B>`)/Traits/Async**: menuntaskan seluruh gelombang roadmap `v5.3.0 → v6.0.0`.

### Linux Direct Cairo Anti-Alias UI (`v5.4.0`, `src/backend/direct_elf_x64_cairo.c`, `src/driver/build.{h,c}`)
- Menambah flag CLI **`--ui=wire|cairo|auto`** (default tetap `wire`, 100% zero-dependency `phnum=3`).
- Mode `cairo` & `auto` memuat `libX11.so.6` + `libcairo.so.2` secara dinamis saat runtime melalui `dlopen`/`dlsym` (`libc.so.6`) memakai token warna/radius `ui_theme.h` yang identik dengan Windows GDI+ — merender sudut rounded rect anti-alias, teks `Sans`, checkmark bundar, knob slider melingkar, progress bar, tab/list aktif, dan `auto` fallback mulus ke X11 wire.
- Terverifikasi live di **WSLg `X0`** (pixel capture & inspeksi visual):
  - `ui_form`: `wire` (`17,504 B`, 7 warna) vs `cairo`/`auto` (`21,792 B`, **709 warna**, `nonbg=24,590`)
  - `net_diag` (`--ui=cairo`): `31,360 B`, **1,406 warna**, `nonbg=116,773`
  - `sci_calc` (`--ui=cairo`): `99,320 B`, **969 warna**, `nonbg=182,632`
- Menolak `--ui=cairo` secara jujur dengan `error[CZ055]` pada `linux-x86`/`linux-arm64` (karena lib `i386`/sysroot `arm64` Cairo tidak tersedia secara lokal).

### `win-arm64` PE64 Emitter (`src/backend/direct_pe_arm64.c`, `src/backend/direct_a64_int.h`)
- Berbagi IR emitter AArch64 (`a64_emit_ir_funcs` + `a64_emit_fmt_stubs`) dengan `direct_elf_arm64.c` (register `x18` yang dicadangkan Windows tidak pernah digunakan).
- Menghasilkan PE32+ AArch64 murni (`Machine=0xAA64`, `Magic=0x020B`, `ImageBase=0x140000000`, `DllCharacteristics=0x0160` PC-relative `ADRP+ADD`/`BL`, plus tree-shaking IAT): `hello.cz` = **`2,560 B`** (`kernel32.dll`), `crypto_barcode_demo.cz` = **`607,232 B`** (`kernel32.dll`, `bcrypt.dll`).
- GUI `*.czi` pada `win-arm64` ditolak bersih dengan `error[CZ055]` hingga host Windows ARM64 fisik tersedia untuk verifikasi GDI+.

### Sistem Tipe & Lowering Lintas Modul (`src/frontend/ast.h`, `parser.c`, `parser_expr.c`, `lower_v2.c`)
- Menambahkan dukungan penuh **generic struct** (`struct Box<T>`, `struct Pair<A, B>`, `Box<i64> { ... }`, `fn wrap<T>(v: T) -> Box<T>`) dan **qualified generic calls** (`mod.pick<i64>(a, b)`).
- Menambahkan golden test [`tests/golden/05_generic_struct.cz`](tests/golden/05_generic_struct.cz) serta uji lintas modul `Box<T>` + `mod.pick<i64>` + `trait`/`impl` + `async`/`await` di `tests/verify_release.ps1` (`V60_XMOD:42,42,42`).

### Batasan di Luar Lingkungan Lokal
- Eksekusi live biner `win-arm64` (hanya header/IAT divalidasi), `libX11`/`libcairo` 32-bit `i386` / `arm64`, VM Windows 7 / hardware x86 32-bit / perangkat USB-IoT fisik, endpoint RPC mainnet publik, dan `git push` (remote belum dikonfigurasi) tetap berada di luar lingkungan lokal.

## [5.6.0] - 2026-12-30

Rilis **Cz-lang v5.6.0 — `cz fmt`, LSP v2 (`hover`/`definition`/`rename`), PE32 `--aslr` `.reloc` & Debug Symbols (`PE32 .cz.map` / `ELF32 .symtab`)**: menyelesaikan gelombang DX/Tooling (`v5.5.0`) dan Enterprise Hardening/Debug (`v5.6.0`) secara menyeluruh.

### Tooling & Produktivitas Developer
- **`cz fmt [file.cz|file.czi|dir] [--check]` (`src/driver/fmt.{h,c}`)**: formatter deterministik dan idempoten untuk `*.cz` & `*.czi` (CRLF→LF, trim spasi akhir baris, indentasi 4 spasi berbasis depth `{}` di luar string/char/komentar, kolaps baris kosong berlebih, dan single trailing newline).
- **LSP v2 (`src/driver/lsp.c`, `cz-lsp 5.5.0`)**: mengimplementasikan `textDocument/hover` (signature deklarasi markdown), `textDocument/definition` (pencarian lintas dokumen terbuka), dan `textDocument/rename` (mengabaikan komentar & string literal). `cz lsp --self-test` kini menguji seluruh 6 kapabilitas (`LSP_OK:caps=6,diags=ok,syms=ok,completion=ok,hover=ok,definition=ok,rename=ok`).

### Enterprise Hardening & Debug Info x86
- **Opt-in PE32 ASLR (`--aslr`, `src/backend/direct_pe32.c`, `src/driver/build.{h,c}`)**: membangun seksi `.reloc` (`IMAGE_REL_BASED_HIGHLOW`), mengaktifkan `DYNAMIC_BASE | NX_COMPAT` (`0x0140`), dan menjaga default PE32 tetap fixed-base super kecil. (`direct_pe64.c` sudah RIP-relative penuh dengan `HIGH_ENTROPY_VA | DYNAMIC_BASE | NX_COMPAT = 0x0160`.)
- **Debug Maps & Symbols**:
  - **`PE32 .cz.map`** (`src/backend/direct_pe32.c` + `LineList` di `src/backend/direct_x86.c`): mencatat `FN` dan `LINE` ke `<out>.cz.map` untuk pemetaan crash address `win-x86`.
  - **`ELF32 .symtab`/`.strtab`/`.shstrtab`** (`src/backend/direct_elf_x86.c`): terverifikasi lewat `readelf -S -s` (5 section header, seluruh fungsi global `print`/`println`/`main` terindeks).

### Sisa Roadmap (`v5.4.0` & `v6.0.0`)
- **`v5.4.0`** (Cairo anti-alias di Linux `--direct`) dan **`v6.0.0`** (`win-arm64` PE64 + monomorphization generik/trait/async lintas modul) dijadwalkan pada rilis berikutnya sesuai [improvement_roadmap_v5.3_to_v6.0.md].

## [5.3.0] - 2026-12-30

Rilis **Cz-lang v5.3.0 — Frontend Modular Split, x86 Register Allocation & Live `win-x86` SChannel TLS/WSS Verification**: membuka ruang pemeliharaan di bawah batas CI `2,200 LOC` dengan memecah `sema.c` dan `parser.c`, menambahkan *linear scan register allocation* 32-bit IA-32 (`ebx`/`esi`/`edi`), serta memverifikasi penuh SChannel TLS/WSS + Host/SNI override + Auto-DNS + EVM ABI secara live di `win-x86`.

### Refactor Modular Frontend (Ruang Napas LOC)
- **`src/frontend/sema.c` (`2,130 → 1,321 LOC`)**: dipecah menjadi `sema.c` + `sema_expr.c` (`789 LOC`) + `sema_internal.h`.
- **`src/frontend/parser.c` (`2,063 → 1,480 LOC`)**: dipecah menjadi `parser.c` + `parser_expr.c` (`561 LOC`) + `parser_internal.h`.
- Seluruh file `.c` di `src/frontend/` kini **`<= 1,480 LOC`** tanpa perubahan perilaku.

### Register Allocation 32-bit x86 (`src/backend/regalloc.{h,c}`, `src/backend/direct_x86.c`)
- Menambah `regalloc_linear_scan_ex(fn, max_regs, allow_64bit, &ra)` agar slot skalar `<= 4B` pada IA-32 dialokasikan ke `ebx`/`esi`/`edi` (sementara `i64`/`u64`/float/agg tetap di stack dengan `push`/`pop` penjaga di sekitar `rep movsb`/`rep stosb`).
- Pengurangan ukuran biner `--opt=1` terukur:
  - `sci_calc_x86.exe`: `75,776 → 63,488 B` (**-16.2%**)
  - `net_diag_x86.exe`: `19,456 → 18,432 B` (**-5.3%**)
  - `sci_calc/test_cli` (`win-x86`): `67,584 → 49,152 B` (`opt=0 → opt=1`, **-27.3%**)
  - `crypto_barcode_demo` (`win-x86` / `linux-x86`): `617,472 → 270,848 B` / `626,780 → 278,528 B` (`opt=0 → opt=1`, **`CRYPTO_BARCODE_ALL_OK`**)

### Verifikasi Live SChannel TLS/WSS di `win-x86` (`tests/verify_release.ps1`)
- Menjalankan suite `v45_suite.cz` penuh terhadap server loopback lokal Python di target PE32 `win-x86`: `VHOST:{"jsonrpc": "2.0", "id": 4, "result": "rpc.cz.local"}`, **`V45_OK` (`rc=0`)** — membuktikan handshake/encrypt/decrypt SChannel 32-bit (`ScHandle=8B`, `SCHANNEL_CRED=56B`), `wss://` ping/pong, Host/SNI override, Auto-DNS dual-stack, dan EVM ABI decoder bekerja end-to-end.

## [5.2.0] - 2026-12-29

Rilis **Cz-lang v5.2.0 — Full `linux-x86` X11 Wire UI & 32-bit Stdlib ABI Parity**: menutup seluruh kesenjangan lokal `v5.1.0` dengan menambahkan UI X11 native murni zero-dependency pada `linux-x86` (paritas penuh lintas 5 target native: `win-x64`, `win-x86`, `linux-x64`, `linux-x86`, `linux-arm64`), memperbaiki 5 bug ABI 32-bit di `std/` dan syscall `lseek`, serta memverifikasi pixel render X11 secara langsung di WSLg Xwayland (`X0`).

### UI X11 Native untuk `linux-x86` (`src/backend/direct_elf_x86.c`)
- Mengganti diagnostik `error[CZ055]` dengan emitter **protokol wire X11 murni** di atas `AF_UNIX` `/tmp/.X11-unix/X0` menggunakan syscall `int 0x80` (tanpa ketergantungan `libX11.so.6`), mendukung `label`, `button`, `tab` (dengan bar aksen aktif dinamis), `input`, `textarea`, `list`, `checkbox`, `progress`, `slider`, `on_load`, `on_timer` (`SYS_poll`), `ButtonRelease`, `KeyPress`, autentikasi `MIT-MAGIC-COOKIE-1`, dan unpack ringkas `ui_texts` ke `.bss`.
- Terverifikasi langsung terhadap server WSLg Xwayland (`X0`) via `QueryTree` + `GetWindowAttributes` + `GetImage`:
  - `ui_form_x64`: `400×290`, `map_state=2`, **`nonbg=3316`** (`17,504 B`)
  - `ui_form_x86` (`qemu-i386`): `400×290`, `map_state=2`, **`nonbg=3316`** (`16,592 B`, **identik pixel-for-pixel**)
  - `ui_form_arm64` (`qemu-aarch64`): `400×290`, `map_state=2`, **`nonbg=3316`** (`17,504 B`, **identik pixel-for-pixel**)
  - `net_diag_x86` (`qemu-i386`): `580×470`, `map_state=2`, **`nonbg=11687`** (`25,040 B`)
  - `sci_calc_x86` (`qemu-i386`): `580×705`, `map_state=2`, **`nonbg=40726`** (`83,632 B`)

### Audit & Perbaikan ABI 32-bit (`std/` & `int 0x80`)
- **`std/time.cz`**: mengubah `LinuxTimespec` menjadi `{ tv_sec: isize, tv_nsec: isize }` (8B di `linux-x86`, 16B di 64-bit) dengan cast eksplisit ke `i64` sebelum perkalian `1000`/`1000000`.
- **`std/net.cz`**: mengubah `NetTimeVal` menjadi `{ tv_sec: isize, tv_usec: isize }` dengan `sizeof(NetTimeVal)` pada `SO_RCVTIMEO`/`SO_SNDTIMEO`, serta memperbaiki offset `DNS_RECORD` di `net_win_dns_lookup` memakai `sizeof(ptr)` (`wtype @8/16, wlen @10/18, data @24/32`).
- **`std/tls.cz`**: mengubah `ScHandle` menjadi `{ dwLower: usize, dwUpper: usize }` (8B Win32 / 16B Win64) dan offset `SCHANNEL_CRED.dwFlags` berbasis `sizeof(ptr)` (`@48` Win32 / `@72` Win64).
- **`src/backend/direct_elf_x86.c`**: memperbaiki stub `cz_linux_lseek` agar melewati `off_hi` (`[esp+0x1C]`) sehingga `edx` membawa `whence` (`[esp+0x20]`), dan menjaga `ecx` (`gc_id`) saat `rep stosd` inisialisasi `CreateWindow`/`CreateGC`.

### Batasan di Luar Lingkungan Lokal
- Pengujian VM Windows 7 / perangkat keras x86 32-bit fisik, periferal USB/IoT fisik, endpoint RPC mainnet publik, dan `git push` (remote belum dikonfigurasi) tetap berada di luar lingkungan lokal.

## [5.1.0] - 2026-12-29

Rilis **Cz-lang v5.1.0 — Tree-Shaking DCE, BSS UI Buffers, `direct_pe64` GDI+ Fixes, Scientific Calculator & Native 32-bit x86 (`win-x86` PE32 & `linux-x86` ELF32)**: memangkas ukuran biner native secara drastis tanpa GC (zero-CRT deterministik), menambahkan aplikasi kalkulator saintifik + konverter unit, dan menghadirkan dukungan penuh arsitektur IA-32/x86 + SSE2 di Windows dan Linux.

### Optimasi Ukuran Biner (Zero-CRT Tree-Shaking)
- **Inter-Procedural Tree-Shaking DCE (`ir_shake_unused()` di `src/ir/ir_opt.{h,c}`, `src/driver/build.c`)**:
  - Melakukan BFS reachability call-graph dari `main` dan seluruh handler UI (`on_load`/`on_timer`/event widget), memangkas fungsi/global/extern tak terpakai (mempertahankan `ExitProcess`), deduplikasi & pruning string literal via FNV-1a, serta menghitung ulang `needs_fmt_rt`. (Target `wasm32` dikecualikan agar fungsi export library tetap utuh.)
- **Conditional `fmt` Runtime & `.bss` `ui_texts`**: memindahkan buffer `ui_texts` dari data terinisialisasi di disk ke `.bss` dengan unpack ringkas NUL-terminated pada `direct_pe64.c`, `direct_elf_x64.c`, dan `direct_elf_arm64.c`, serta hanya memancarkan stub `fmt` saat `mod->needs_fmt_rt` bernilai true.
- **Pengukuran pengurangan ukuran (`win-x64` / Linux ELF64)**:
  - `hello.exe`: `2,560 → 2,048 B` (`hello_x86.exe`: `2,048 B`)
  - `net_diag.exe`: `83,456 → 22,016 B` (**-73.6%**); `net_diag_x86.exe`: `19,456 B`
  - `net_diag_x64.elf`: `33,728 → 27,072 B` (**-19.7%**); `net_diag_arm64.elf`: `27,072 B`
  - `sci_calc.exe`: `108,032 → 79,872 B` (**-26.1%**); `sci_calc_x86.exe`: `75,776 B`
  - `ui_counter.exe`: `13,824 → 10,752 B` (`ui_counter_x86.exe`: `8,192 B`)
  - `ui_form.exe`: `13,824 → 10,752 B` (`ui_form_x86.exe`: `8,704 B`)
  - `serial_monitor.exe`: `15,872 → 10,752 B` (`serial_monitor_x86.exe`: `9,216 B`)

### Dukungan Arsitektur x86 (32-bit IA-32 + SSE2)
- **`src/frontend/sema.c`**: `sizeof(ptr) == sizeof(isize) == sizeof(usize) == 4` untuk target `x86` (serta `wasm32`).
- **`src/backend/direct_x86.c` & `src/backend/direct_x86_int.h`**: emitter IR IA-32 + SSE2 bersama (helper 64-bit `div`/`mod`/`shl`/`shr`/`sar`, ring buffer `fmt`, probe halaman stack 4 KB untuk frame besar seperti `mlkem768_keygen` di Windows).
- **`src/backend/direct_pe32.c` (`--target=win-x86`)**: emitter PE32 zero-CRT (`Machine=0x014C`, fixed base `0x00400000`, `SizeOfStackReserve=4MB`), import DLL stdcall Win32 sembarang, dan **UI GDI+ anti-alias penuh** (teruji visual pada 6 sampel termasuk `sci_calc_x86.exe` & `net_diag_x86.exe`).
- **`src/backend/direct_elf_x86.c` (`--target=linux-x86`)**: emitter ELF32 zero-libc (`EM_386`, base `0x08048000`), 22 stub syscall `int 0x80`, dynamic linking `.so` (`PT_INTERP /lib/ld-linux.so.2`, `PT_DYNAMIC/DT_REL`). Teruji di `qemu-i386`: `hello`, `sci_calc/test_cli`, dan `crypto_barcode_demo` (**`CRYPTO_BARCODE_ALL_OK`** incl. X25519, BIP-340, ML-KEM-768, AES-256-GCM, 1D/2D barcode).

### Perbaikan Bug & Aplikasi Referensi Baru
- **`src/ir/ir_gen.c` (`IR_LOAD` deref `*ptr`)**: memperbaiki `ins->src_type` pada operator dereference `*ptr` dari tipe pointer menjadi tipe pointee (`e->resolved_type`) sehingga load agregat/scalar via `*ptr` di backend 32-bit (`x86` & `wasm32`) tidak membaca 4 byte alamat pointer.
- **`src/backend/direct_x86.c`**: memindahkan scratch `IR_ITOF`/`IR_FTOI` ke `[ebp-32..-13]` agar tidak menimpa register tersimpan `ebx/esi/edi`; memperbaiki `IR_UI_GET_VALUE` agar menyimpan penuh 64-bit (`edx:eax` dengan `cdq` di `direct_pe32.c`).
- **`src/backend/direct_pe32.c`**: memperbaiki clobber register `ebx` pada `p32_emit_tab_labels` yang membuat jendela dengan kontrol `tab` (`net_diag_x86`, `sci_calc_x86`) gagal `WM_PAINT`.
- **`src/backend/direct_pe64.c`**: memperbaiki 4 bug render GDI+ (`pe_draw_text` clobber `r15` + overlap lokal, `pe_round_rect` clobber `xmm4/5` & `radius <= 0`, kapasitas `hit_done_jmps[64→256]`, dan split label `tab`).
- **`examples/sci_calc/`**: aplikasi kalkulator saintifik + konverter unit 6 kategori (`Panjang`, `Massa`, `Suhu`, `Data`, `Sudut`, `Kecepatan`) dengan `test_cli.cz` teruji di seluruh 5 target native (`win-x64`, `win-x86`, `linux-x64`, `linux-x86`, `linux-arm64`).

### Batasan di Luar Lingkungan / Cakupan Saat Ini
- UI X11 langsung untuk `linux-x86` belum diimplementasikan (`direct_elf_x86.c` memancarkan diagnostik jujur `error[CZ055]`); UI GDI+ native untuk `win-x86` sudah aktif penuh.
- Pengujian VM Windows 7 / perangkat keras x86 32-bit fisik, periferal USB/IoT fisik, RPC mainnet publik, dan remote Git berada di luar lingkungan lokal.

## [5.0.0] - 2026-12-29

Rilis **Cz-lang v5.0.0 — Audit & Perfection**: menutup seluruh temuan audit `v4.3`–`v4.6` dengan verifikasi bit-exact NIST/FIPS/ISO, decoder 1D/2D murni Cz-lang, perbaikan 2 bug spec 2D, serta ABI pointer/slice 32-bit native pada `wasm32`.

### Audit & Perbaikan Bug Kritis
- **`std/matrix2d.cz` (QR Code, ISO/IEC 18004)**: memperbaiki bug `qr_draw_format` untuk bit `i == 8` yang sebelumnya jatuh ke cabang `14 - i = 6` dan menimpa kolom timing pattern 6 (`RS_syns_zero=True` terverifikasi terhadap verifier Python independen).
- **`std/matrix2d.cz` (Aztec Code Compact, ISO/IEC 24778)**: memperbaiki geometri layer data yang sebelumnya tumpang tindih dengan mode ring (`d = 5 + li*2 + 1` → `d = 7 + li*2`), panjang lengan non-overlap (`side - 2` → `arm = 2*d - 1`, kapasitas L1 `104 >= 102` bit), kondisi bit-stuffing (`(w >> 1) == 0` / `(mask >> 1)`), serta menambahkan panjang diperluas 11-bit Byte Shift (`len = 32..55`) sehingga **Layer 4 (`27×27`)** aktif penuh.
- **`std/matrix2d.cz` & `std/barcode.cz` (Decoder Murni Cz-lang)**: menambah decoder terverifikasi Reed-Solomon `qr_decode_m` (V1–V6 multi-block), `datamatrix_decode` (10×10–24×24), `aztec_compact_decode` (L1–L4), `barcode_decode_code128b`, dan `barcode_decode_ean13`.
- **Native `wasm32` 32-bit Pointer/Slice ABI & Auto-Sized Memory (`src/frontend/sema.h`, `src/frontend/sema.c`, `src/ir/ir_gen.c`, `src/backend/direct_wasm32.c`, `src/driver/build.c`)**:
  - `sema` kini memahami `target_arch = "wasm32"` (`sizeof(ptr) == sizeof(isize) == sizeof(usize) == 4`, `sizeof(str) == sizeof([]T) == 8`, alignment 4B); `ir_gen` memakai `ty_ptr->size` untuk offset field `str.len`; `direct_wasm32` memetakan `TY_ISIZE`/`TY_USIZE` ke `i32` dan menghitung jumlah halaman linear memory secara otomatis (minimal 4 halaman + ≥ 256 KiB ruang stack/heap).
  - [wasm_wasi.cz](examples/wasm_wasi.cz) kini memakai field `buf: ptr` native tanpa workaround `u32`.

### Verifikasi Standar Independen (Bit-Exact)
- **ML-KEM-768 (`std/pqc.cz`, FIPS 203)** cocok bit-per-bit terhadap referensi Python FIPS 203 independen (`d=0x11×32, z=0x22×32, m=0x33×32`):
  - `EK_SHA256`: `27ee97675ef5c87eab6f25d7348c278ff46ed744eb5ffd7076edc87a00bffa3b`
  - `DK_SHA256`: `6b2f3d247111e62631c012de65d05090011c7ff3830752cb00bea35ab5b976c2`
  - `CT_SHA256`: `880a7378ab0824e20ea40f5dc9bb4c75e5c7ab4735facbf9c963688f279899be`
  - `SS_HEX   `: `dea5fdd2340a17c7507d1fe5c0609bcba4190e08007d5f7f98c8fecab10bc8fa`
- **AES-256-GCM (`std/aead.cz`, NIST SP 800-38D)**: lulus TC13 (`tag=530f8afbc74536b9a963b4f1c4cb738b`) dan TC14 (`ct=cea7403d4d606b6e074ec5d3baf39d18`, `tag=d0d1c8a799996bf0265b98b5d48ab919`).
- **ISO/IEC 18004 / 16022 / 24778**: sindrom Reed-Solomon nol (`RS_syns_zero=True`) diverifikasi dengan skrip Python independen dan roundtrip encode→decode murni Cz-lang lulus untuk QR V1–V6 (`21×21..41×41`), Data Matrix (`10×10..24×24`), Aztec Compact (`L1..L4`, `15×15..27×27`), Code 128B, dan EAN-13 di `win-x64`, `linux-x64`, dan `linux-arm64` QEMU.

### Batasan di Luar Lingkungan Lokal
- Pengujian VM Windows 7 fisik, audit *side-channel* perangkat keras HSM FIPS 140-3, printer/scanner USB fisik, endpoint RPC mainnet publik, deployment on-chain (Stylus/CosmWasm), serta *hardware wallet* fisik berada di luar cakupan pengujian lokal.

## [4.6.0] - 2026-12-29

Rilis **Cz-lang v4.6.0 — Modern Cryptography, Post-Quantum ML-KEM-768 (FIPS 203), 1D/2D Barcodes & Dot-Matrix/Label Printer Languages**: memperluas stdlib menjadi **40 modul embedded** (`2,318,900+ B`) murni Cz-lang zero-CRT.

### Kriptografi Modern & Post-Quantum (`std/`)
- **`std/csprng.cz`**: CSPRNG OS native lintas platform (`bcrypt.dll::BCryptGenRandom` Win7–11 & `/dev/urandom` Linux).
- **`std/crypto.cz`**: menambah `ct_eq` (constant-time compare), `shake128_hash`/`shake256_hash` (FIPS 202 XOF), `hkdf_sha256`/`hkdf_sha512` (RFC 5869), `blake2b_hash`/`blake2s_hash` (RFC 7693), `blake3_hash` (multi-chunk Merkle tree), `pbkdf2_hmac_sha256`, dan `scrypt_derive` (RFC 7914).
- **`std/aead.cz`**: `chacha20_block`/`hchacha20`/`chacha20_xor`, `poly1305_mac` (RFC 8439 radix 2^26), `chacha20_poly1305_encrypt`/`decrypt`, `xchacha20_poly1305_encrypt`/`decrypt`, serta `aes256_encrypt_block` (FIPS 197) + `ghash` + `aes256_gcm_encrypt`/`decrypt` (NIST SP 800-38D).
- **`std/x25519.cz`**: `x25519_scalarmult`/`x25519_pubkey` (RFC 7748 Montgomery ladder dengan `cswap`) dan **`bip340_schnorr_sign`/`verify`** (Bitcoin Taproot).
- **`std/pqc.cz`**: **ML-KEM-768 (FIPS 203 / Kyber-768)** lengkap (`sha3_512_hash`, NTT/INTT `q=3329`, `mlkem768_keygen`, `mlkem768_encaps`, `mlkem768_decaps` dengan *implicit rejection* constant-time `ct_eq`).

### Barcode 1D, Matrix 2D & Bahasa Printer (`std/`)
- **`std/barcode.cz`**: generator bitmap 1D murni + SVG (`barcode_code128b`, `barcode_code39`, `barcode_ean13`, `barcode_upca`, `barcode_ean8`, `barcode_itf14`, `barcode_codabar`, `barcode1d_to_svg`).
- **`std/matrix2d.cz`**: generator 2D murni dengan Reed-Solomon `GF(2^m)` generik (`rs_compute_ecc`), ekspor SVG & raster ESC/POS `GS v 0` (`matrix2d_to_svg`, `matrix2d_to_escpos_raster`):
  - **QR Code** (ISO/IEC 18004, V1–V6, Byte mode, ECC Level M, auto-mask penalty)
  - **Data Matrix ECC 200** (ISO/IEC 16022, 10×10–24×24, ASCII encodation, `GF(256)` poly `0x12D`, Utah placement Annex F)
  - **Aztec Code Compact** (ISO/IEC 24778, Layer 1–4, mode message RS `GF(16)`)
- **`std/printer.cz`**: menambah **Epson ESC/P** dot-matrix (`escp_init`, `escp_bold`, `escp_condensed`, `escp_cpi`, `escp_text_line`, `escp_form_feed`, `escp_bit_image_8pin`), **Zebra ZPL II** (`zpl_start`/`end`/`text`/`code128`/`qr`/`datamatrix`/`aztec`), dan **TSC TSPL** (`tspl_begin`/`barcode`/`qr`/`dmatrix`/`print`).
- **Contoh baru**: [crypto_barcode_demo.cz](examples/crypto_barcode_demo.cz) (teruji identik di `win-x64`, `linux-x64`, dan `linux-arm64` QEMU).

### Catatan Jujur / Batasan
- Vektor kriptografi diverifikasi terhadap FIPS 202/197, RFC 5869/7693/7748/7914/8439, BIP-340 (`e907831f...`), dan BLAKE3 (`6437b3ac...`); ML-KEM-768 lulus uji penuh `KeyGen -> Encaps -> Decaps` + *implicit rejection* (belum dibandingkan bit-per-bit dengan NIST KAT `.rsp` eksternal).
- Generator 2D (`qr_encode_m`, `datamatrix_encode`, `aztec_compact_encode`) menghasilkan matriks valid terstruktur & raster/SVG (belum diverifikasi dengan decoder kamera/zbarimg eksternal karena tool tersebut tidak terpasang di lingkungan uji).
- Implementasi kriptografi ditulis dalam pure Cz-lang fungsional tanpa audit side-channel hardware/assembly (bukan pengganti HSM terverifikasi FIPS 140-3).

## [4.5.0] - 2026-12-29

Rilis **Cz-lang v4.5.0 — Windows SChannel TLS/WSS (Win7–11), Auto-DNS Dual-Stack, EVM ABI Decoder & WASM Host Imports / Floats**: menutup seluruh batasan fungsional `v4.3.0` dan `v4.4.0` dengan implementasi native zero-CRT.

### Perubahan Utama
- **Native Windows SChannel TLS (`std/tls.cz`, `secur32.dll`)**:
  - Menambah `ScTlsConn` dan fungsi `tls_sc_open_sock`/`ipv4`/`ipv6`/`host`, `tls_sc_write`, `tls_sc_read`, `tls_sc_close`, serta `tls_sc_get_body_*`/`tls_sc_post_json_*` berbasis `AcquireCredentialsHandleW`, `InitializeSecurityContextW`, `QueryContextAttributesW`, `EncryptMessage`, `DecryptMessage`, dan `HeapAlloc`/`HeapFree` (zero-leak, ABI Win64 terverifikasi: `SCHANNEL_CRED=80B`, `SecBuffer=16B`, `SecPkgContext_StreamSizes=20B`).
  - Mengarahkan `tls_get_body_ipv4_ex`, `tls_post_json_ipv4_ex`, `tls_get_body_ipv6_ex`, dan `tls_post_json_ipv6_ex` Windows ke SChannel sehingga mendukung **Host & SNI override eksplisit** serta kompatibel **Windows 7 SP1 – Windows 11**.
- **WebSocket `wss://` SChannel + Ping/Pong & Auto-DNS (`std/ws.cz`)**:
  - Windows `wss://` beralih dari WinHTTP WebSocket (Win8+) ke raw RFC 6455 di atas **SChannel (`mode = 3`)** — kini bekerja pada **Windows 7 SP1 – Windows 11**, mendukung override `Host`/`SNI`, dan **`ws_conn_send_ping` aktif di semua OS & mode**.
  - `ws_open_url("ws://..." | "wss://...")` dan `wss_open_host` kini otomatis me-resolve hostname (IPv4/IPv6 dual-stack) di **Linux maupun Windows**.
- **Auto-DNS Resolver Lintas OS (`std/net.cz`)**:
  - Linux membaca nameserver pertama (IPv4/IPv6) dari `/etc/resolv.conf` (`net_parse_first_nameserver`, `net_linux_get_nameserver`) dengan fallback `1.1.1.1`; Windows memakai `dnsapi.dll::DnsQuery_A` (`A` & `AAAA`, `DnsFree`).
  - Menambah `net_resolve_host_ipv4_or_v6`, `net_resolve_host_ip`, dan `net_tcp_connect_host`.
- **EVM ABI Decoder & URL JSON-RPC (`std/web3.cz`)**:
  - Menambah `abi_decode_u256`, `abi_decode_u64` (cek overflow 192-bit atas), `abi_decode_bool`, `abi_decode_address` (cek 12B atas), `abi_encode_bytes_dyn`, `abi_decode_bytes_dyn`, `abi_encode_u256_array_dyn`, `abi_decode_u256_array_dyn`.
  - Menambah `rpc_call_url_json("http://..." | "https://...", method, params_json, id, out, cap, verify_cert)` dengan auto-DNS IPv4/IPv6 dan SChannel Host/SNI di Windows.
- **Direct WebAssembly Host Imports (WASI) & Float Ops (`src/backend/direct_wasm32.c`, `examples/wasm_wasi.cz`)**:
  - Memancarkan **Import Section (`id=2`)** dengan *reachability DCE* (hanya `extern` yang benar-benar dipanggil oleh `IR_EXTERN_CALL`, sehingga `kernel32.dll::ExitProcess` bawaan tidak bocor ke `.wasm`).
  - Mendukung `extern "env"` / `extern "wasi_snapshot_preview1"` serta seluruh operasi float `f32`/`f64` (`IR_FADD`/`FSUB`/`FMUL`/`FDIV`/`FNEG`, `IR_FCMP_*`, `IR_ITOF`/`FTOI`/`FCAST`, dan fallback return float).
  - Contoh baru [wasm_wasi.cz](examples/wasm_wasi.cz) teruji di Node.js (`rc=0`, `fee=215`, `logs=1025`, `stdout="WASI_OK\n"`).

### Catatan Jujur / Batasan
- Uji jaringan (`v4.3`–`v4.5`) dilakukan terhadap server loopback lokal (`127.0.0.1`/`::1`/`localhost`), bukan endpoint mainnet publik atau VM Windows 7 fisik (namun seluruh simbol yang dipakai `secur32.dll`/`dnsapi.dll`/`ws2_32.dll` merupakan API OS Windows 7 SP1+).
- Struct pointer pada `wasm32` masih memakai ukuran field `sema` 64-bit; untuk ABI WASI `ciovec` gunakan `{ buf: u32, len: u32 }`. Deployment otomatis on-chain (Stylus/CosmWasm) dan driver hardware wallet fisik berada di luar ruang lingkup stdlib.

## [4.4.0] - 2026-12-29

Rilis **Cz-lang v4.4.0 — Full IPv6 (`AF_INET6`), DNS `AAAA`, `ws://`/`wss://` URL Client & Dual-Stack Parity**: melengkapi stack jaringan & Web3 zero-CRT dengan dukungan IPv6 penuh, WebSocket terenkripsi (`wss://`) lintas Windows & Linux, serta perbaikan `MSG_NOSIGNAL` untuk Linux TCP `send`.

### Perubahan Utama
- **`std/net.cz`**:
  - Menambah `SockAddrIn6` (28B), konstanta OS-specific `AF_INET6`/`IPV6_V6ONLY`, `net_strip_ipv6_brackets`, parser **RFC 4291** `net_parse_ipv6` (termasuk kompresi `::` & IPv4-mapped `::ffff:127.0.0.1`), dan formatter kanonis **RFC 5952** `net_format_ipv6`.
  - Menambah socket TCP/UDP IPv6 (`net_tcp6_open`/`connect`/`listen`/`listen_loopback`, `net_udp6_open`/`sendto`/`recvfrom`, `net_tcp_connect_host_ip`).
  - Menambah resolver **DNS `AAAA` (RFC 3596)** lewat IPv4 & IPv6 (`net_dns_build_query_type`, `net_dns_parse_rr_checked`, `net_dns_parse_aaaa_checked`, `net_dns_resolve_aaaa_via`, `net_dns_resolve_aaaa_v6`).
  - Memperbaiki `net_tcp_send` Linux agar memakai `cz_linux_sendto(..., MSG_NOSIGNAL=0x4000, ...)` sehingga peer yang menutup koneksi tidak mengirim `SIGPIPE` fatal.
- **`std/http.cz`**: mengekstrak `http_exchange_on_sock` serta menambah `http_send_raw_ipv6_timeout`, `http_get_ipv6_timeout`, `http_get_ipv6`, dan `http_post_json_ipv6`.
- **`std/tls.cz`**:
  - Windows: menambah `tls_win_format_host` (otomatis membungkus literal IPv6 dengan `[...]` agar `WinHttpConnect` tidak menolak dengan error `12005`), serta `tls_get_body_ipv6_ex` dan `tls_post_json_ipv6_ex`.
  - Linux: mengekstrak `tls_ssl_open_fd`/`write`/`read`/`close`/`open_ipv4`/`open_ipv6`/`open_host_ip` dan `tls_http_ssl_exchange`, serta menambah `tls_get_body_ipv6_ex` dan `tls_post_json_ipv6_ex`.
- **`std/ws.cz`**:
  - Menambah `WsConn` terpadu dengan dukungan **`ws://` dan `wss://`**, IPv4 & IPv6, serta parser URL `ws_open_url("ws://[host]:port/path" | "wss://[host]:port/path", verify_cert, &conn)` (`wss_open_host`, `wss_open_ipv4`, `wss_open_ipv6`, `ws_open_ipv4`, `ws_open_ipv6`, `ws_conn_send_text`/`binary`/`ping`/`recv`/`close`).
  - Windows `wss://` memakai **`winhttp.dll`** WebSocket (`WinHttpWebSocketCompleteUpgrade`, `Send`, `Receive`, `Close`; Win8–11); `ws://` memakai raw RFC 6455 (Win7–11). Linux `wss://` memakai **`libssl.so.3`** OpenSSL. Wrapper lama `ws_connect_ipv4`/`ws_send_text`/`ws_recv_frame`/`ws_close` tetap kompatibel penuh (plus `ws_connect_ipv6`).
- **`std/web3.cz`**: menambah `rpc_call_http_ipv6`, `rpc_call_https_ipv6`, dan `ws_rpc_subscribe`.

### Catatan Jujur / Batasan
- Di Windows 7, `WinHttpWebSocket*` belum tersedia (butuh Windows 8+ untuk `wss://`); `ws://` tetap berjalan di Windows 7–11.
- Di Linux, `ws_open_url("wss://hostname/...")` saat ini menerima literal IPv4/IPv6 (belum auto-resolve DNS bawaan di dalam `ws_open_url`; resolve dulu via `net_dns_resolve_via` / `net_dns_resolve_aaaa_via`).
- `ws_conn_send_ping` pada mode WinHTTP `wss://` mengembalikan `false` karena WinHTTP mengelola ping/pong secara otomatis.

## [4.3.0] - 2026-12-29

Rilis **Cz-lang v4.3.0 — Web3 Standard Library & Direct WebAssembly (`wasm32`) Backend**: menambahkan **7 modul Web3 murni zero-CRT** (`34` modul embedded total, `1,259,625 B`), perluasan `std/crypto.cz`, `std/strbuf.cz`, & `std/tls.cz` (`POST JSON`), emitter binary **`--target=wasm32`** langsung dari IR tanpa toolchain eksternal, serta perbaikan bug format angka `0` di backend `linux-arm64`.

### Modul Baru & Perluasan (`std/`, 34 modul embedded)
- **`std/u256.cz`**: aritmetika bigint 256/512-bit (`U256`, `U512`, `u64_mul_wide` tanpa `__int128`, `mod_mul`/`mod_pow`/`mod_inv_prime`, encode/decode BE & LE).
- **`std/encoding.cz`**: `hex_encode`/`hex_encode_0x`/`hex_decode`, `base64_encode`/`decode`, `base58_encode`/`decode`, `base58check_encode`/`decode`, dan `bech32_encode_segwit` (BIP-173 & BIP-350).
- **`std/crypto.cz`**: menambah `keccak_f1600`, `keccak256_hash`, `sha3_256_hash`, `ripemd160_hash`, `hash160`, `sha512_*`, `hmac_sha512`, `pbkdf2_hmac_sha512_64`, dan `sha1_hash`.
- **`std/secp256k1.cz`**: kurva eliptik Jacobian secp256k1 (`secp_mul`, `secp_pubkey_from_priv`, compressed/uncompressed encode, `secp_sign` low-S BIP-62 + `recid`, `secp_verify`, `secp_recover`/`ecrecover`).
- **`std/ed25519.cz`**: Ed25519 RFC 8032 §5.1 (`ed25519_pubkey`, `ed25519_sign`, `ed25519_verify`).
- **`std/wallet.cz`**: `bip39_mnemonic_to_seed` (PBKDF2-HMAC-SHA512 2048 putaran), `bip32_master`/`bip32_derive_child` (hardened & normal), `eth_address_eip55`, `btc_p2pkh_address`, `btc_p2wpkh_address`, dan `sol_address_from_seed`.
- **`std/ws.cz`**: klien WebSocket **RFC 6455** (`ws_compute_accept`, `ws_connect_ipv4`, masked `ws_send_frame`/`ws_send_text`, `ws_recv_frame`, `ws_close`).
- **`std/web3.cz`**: encoder **RLP**, encoder **EVM ABI** (`abi_selector`, `abi_erc20_transfer`, `abi_erc20_balance_of`), penandatangan transaksi **EIP-1559 Type-2** (`eth_sign_eip1559_tx`), `eth_personal_sign_hash` (EIP-191), dan klien JSON-RPC HTTP/HTTPS (`eth_rpc_block_number_http`, `sol_rpc_get_slot_http`, `btc_rpc_block_count_http`).
- **`std/tls.cz` & `std/strbuf.cz`**: menambah `tls_post_json`, `tls_post_json_ex`, `tls_post_json_ipv4_ex` (WinHTTP Windows & OpenSSL `libssl.so.3` Linux) serta `strbuf_push_bytes`.

### Backend & Bugfix
- **Direct WebAssembly Emitter (`src/backend/direct_wasm32.c`, `--target=wasm32`)**: memancarkan modul `.wasm` standalone (`\0asm` v1, exported `memory`, global stack pointer, structured `loop/block/br_table` dispatcher, i32/i64/f32/f64, linear-memory frame untuk struct/array/address-taken scalar & param, global state persistent) tanpa Emscripten/LLVM/wabt. Menolak OS `extern` call langsung secara eksplisit (`CZ055`).
- **Fix `src/backend/direct_elf_arm64.c`**: memperbaiki patch instruksi cabang tak bersyarat `sj` (`a64_patch_cb` → `a64_patch_b`) di helper interpolasi bilangan `0` (`fmt_int`) yang sebelumnya melompat salah offset pada nilai `0` di ARM64 (tertangkap oleh `SECP256K1_ECRECOVER_OK:0`).
- **Contoh baru**: `examples/web3_demo.cz` (vektor resmi lintas `win-x64`, `linux-x64`, `linux-arm64`) dan `examples/wasm_contract.cz`.

## [4.2.0] - 2026-12-29

Rilis **Cz-lang v4.2.0 — Native OS Anti-Aliased UI (GDI+ Windows 7–11 & Cairo Linux)**: menyatukan seluruh renderer UI (`pal/win/cz_ui_win.c`, `preview`, `design`, `direct_pe64`, `pal/linux/cz_ui_x11.c`, `direct_elf_{x64,arm64}`) di bawah token desain tunggal `src/common/ui_theme.h`, mengganti gambar kotak/GDI datar dengan **GDI+ Flat C API** di Windows 7–11 dan **dynamic Cairo + X11 (`dlopen`)** di Linux.

### Perubahan Utama
- **Shared design tokens (`src/common/ui_theme.h`)**: satu sumber kebenaran palet Slate/Blue (`dark` & `light`, input `#0B1120`, accent `#2563EB`), radius sudut (`6`/`5`/`4`/`5`/`5`), `CZ_UI_LIST_ROW_H = 22`, dan makro ARGB/COLORREF/RGB.
- **Windows GDI+ Flat C API (`pal/win/ui_gdip_win.h`)**: dynamic loader `gdiplus.dll` zero-CRT (tanpa `.lib` tambahan, native di Windows 7–11), `SetProcessDPIAware()`, double-buffering `BitBlt`, `SmoothingModeAntiAlias`, `TextRenderingHintClearTypeGridFit` `Segoe UI` UTF-16, checkmark round-cap, dan slider knob bundar. Diterapkan pada:
  - `pal/win/cz_ui_win.c` (compiled binaries `--asm=nasm/ml64`)
  - `src/driver/preview.c` (`cz preview`)
  - `src/driver/design.c` (`cz design` Win32)
  - `src/backend/direct_pe64.c` (`cz build --direct` GUI, memperbaiki alignment stack Win64 16B & menyelaraskan palet yang sebelumnya berbeda)
- **Linux Cairo + X11 (`src/driver/ui_cairo_linux.h`)**: dynamic `dlopen("libX11.so.6")` + `dlopen("libcairo.so.2")` (nol header `-dev`, nol flag linker `-l`), double-buffering `cairo_push_group`/`pop_group_to_source`, rounded rect, slider knob bundar, checkmark round-cap, UTF-8 text rendering, dengan fallback otomatis ke X11 core protocol pada sistem minimal/headless. Diterapkan pada `src/driver/preview_linux.c` dan `src/driver/design.c` (Linux).
- **X11 Core Protocol parity (`pal/linux/cz_ui_x11.c`, `direct_elf_x64.c`, `direct_elf_arm64.c`)**: menyatukan palet ke `ui_theme.h`; `pal/linux/cz_ui_x11.c` menambahkan `PolyFillArc`/`PolyArc` rounded rect & `PolyLine` checkmark tanpa menambah dependensi libc.

### Catatan Kompatibilitas Windows 7–11
- Binary runtime & `direct_pe64.c` tetap `OS=6.0 / Subsystem=6.0` (tanpa API khusus Windows 10+).
- Batasan `std/` di Windows 7 yang perlu diketahui: `std/sqlite.cz` memakai `winsqlite3.dll` (bawaan Win10+), `std/tls.cz` butuh KB3140245/registry TLS 1.2 pada Win7 unpatched, `std/bt.cz` tanpa native BLE GATT di Win7, dan `mfplat.dll`/`winbio.dll` dapat absen di edisi Win7 N/KN.

## [4.1.0] - 2026-12-29

Rilis **Cz-lang v4.1.0 — Hardware, Peripherals & IoT Standard Library**: menambahkan inline syscall `cz_linux_ioctl` lintas `direct_elf_{x64,arm64}` & `pal/linux/*.S`, *reachability DCE* untuk dependensi dinamis ELF64 (menghapus `DT_NEEDED` dari modul `std/` yang tidak dipanggil), serta **11 modul baru** (`27` modul embedded total, `716 KB`) untuk perangkat IoT dan periferal eksternal.

### Modul Baru (`std/`, 27 modul embedded)
- **`std/serial.cz`**: driver UART/RS-232/USB-CDC lintas OS (`DCB`/`COMMTIMEOUTS` Win32 & `termios` `TCGETS`/`TCSETS` Linux), plus `serial_read_line`.
- **`std/gpio.cz`**: Linux GPIO chardev ioctl v1 (`gpiochip*`), helper sysfs PWM & IIO ADC (stub aman lintas kompilasi di Windows).
- **`std/i2c.cz`** & **`std/spi.cz`**: bus I2C (`/dev/i2c-*`, `I2C_SLAVE=0x0703`) dan SPI full-duplex (`/dev/spidev*.*`, `SPI_IOC_MESSAGE(1)`, struct `spi_ioc_transfer` 32B eksak).
- **`std/mqtt.cz`**: klien **MQTT 3.1.1** zero-allocation lintas OS (`CONNECT`/`CONNACK`, `SUBSCRIBE`/`SUBACK`, `PUBLISH` QoS 0, `PINGREQ`/`PINGRESP`, `DISCONNECT`, parser payload `PUBLISH`).
- **`std/printer.cz`**: builder ESC/POS (text, align, bold, CODE128, QR `GS ( k`, cut), raw TCP port `9100` (JetDirect/LAN/WiFi), Win32 `winspool.drv` (`DOC_INFO_1W`), Linux `/dev/usb/lp0` & `libcups.so.2`.
- **`std/usb.cz`**: decoder HID barcode usage ID -> ASCII, Win32 `hid.dll`/`setupapi.dll`/`winusb.dll`, dan Linux `libusb-1.0.so.0`.
- **`std/wifi.cz`**: Win32 `wlanapi.dll` + `iphlpapi.dll` (`wifi_service_ready`, `wifi_iface_count`, `net_best_iface_index`) dan reader Linux `/proc/net/wireless` & `/proc/net/dev`.
- **`std/bt.cz`**: parser BLE Advertisement AD-structure (`bt_parse_ad_field`), Win32 `bthprops.cpl`, serta socket raw `AF_BLUETOOTH=31` (`BTPROTO_HCI`/`BTPROTO_RFCOMM`) Linux.
- **`std/camera.cz`**: driver Linux V4L2 (`/dev/video*`, `VIDIOC_QUERYCAP`/`S_FMT`/`STREAMON`/`STREAMOFF`) dan Windows Media Foundation (`mfplat.dll`, `mf.dll::MFEnumDeviceSources`, `mfreadwrite.dll`).
- **`std/biometric.cz`**: fingerprint reader (Win32 `winbio.dll` / Linux `libfprint-2.so.2`) dan document scanner (Linux `libsane.so.1` / Win32 `ole32.dll` COM untuk WIA).

### Compiler & Runtime
- **`cz_linux_ioctl`** (`x86-64=16`, `AArch64=29`) di `direct_elf_dyn.c`, `direct_elf_x64.c`, `direct_elf_arm64.c`, dan `pal/linux/cz_sys_{linux,arm64}.S` (plus `unlink`/`mkdir`/`lseek` di `pal/linux/*.S` untuk paritas penuh).
- **Reachability DCE (`elf_compute_reachable`)** di `direct_elf_dyn.c`: hanya simbol `.so` dari fungsi yang benar-benar terjangkau dari `main`/event UI yang dimasukkan ke `DT_NEEDED`, sehingga `examples/iot_gateway.cz` menjadi ELF64 ARM64 statis murni (`phnum=3`) yang berjalan langsung di `qemu-aarch64` tanpa `libcups`/`libusb`.
- **Perbaikan ABI:** memperbaiki export DLL `MFEnumDeviceSources` dari `mfplat.dll` ke **`mf.dll`** (tertangkap uji live `STATUS_ENTRYPOINT_NOT_FOUND`).

## [4.0.0] - 2026-12-29

Rilis **Cz-lang v4.0.0 GA — Security Hardening, Cross-OS Parity, Monolith Decomposition & Production Readiness**: menuntaskan seluruh 5 wave audit stabilisasi (`v3.6.0`–`v4.0.0`) tanpa P0/P1 tersisa.

### Security & Stability (Wave 1–3)
- **Parser recursion cap (`CZ015`)** di `src/frontend/parser.c` (`CZ_MAX_PARSE_DEPTH = 256`), mencegah stack overflow pada input bersarang dalam (`10,000` tanda kurung).
- **Hardening `src/driver/pkg.c`**: validasi nama paket & anti path-traversal (`..`, `/`, `\`), upsert deduplikasi `cz.toml`, strict HTTP `200` status check, timeout socket `10s`, chunked decoding, serta reject direktori/file >64 MB di `pkg_read_file()`.
- **Process execution aman di `src/driver/build.c`**: mengganti `popen()` dengan `pipe()`+`fork()`+`execv()`+`waitpid()` (`EINTR`-safe) dan penulisan atomik `lm_add()`.
- **Unified limits (`src/common/limits.h`)**: menyelaraskan `CZ_UI_TEXT_CAP = 512` dan `CZ_UI_MAX_NODES = 256` di seluruh emitter (`direct_pe64`, `direct_elf_x64`, `direct_elf_arm64`), `preview`, `design`, dan `pal/`.
- **Error & parsing hygiene**: menghapus seluruh `atoi()` di `src/` (diganti `cz_parse_int_checked()`), flag OOM eksplisit pada `DirectBin`/`FixList`/`A64FixList`, depth-aware JSON parser di `src/driver/lsp.c`, serta guard `#if target.os == "linux"` di `examples/serial_reader.cz`.

### Correctness, Cross-OS Parity & Stdlib Depth (Wave 2 & 5)
- **Heap-grown `ElfDynTable`** di `src/backend/direct_elf_dyn.c`: menghapus batas statis `256` extern / `128` dinamis / `16` library `.so` (teruji `140` extern lintas `20` `.so` pada `linux-x64` & `linux-arm64`).
- **Windows PE64 `.cz.map` debug map** (`direct_emit_pe64_map`): memancarkan daftar `SOURCE`, `FN <rva> <va> <name>`, dan `LINE <rva> <va> <line>` berdampingan dengan `.exe` hasil `--direct`.
- **Perluasan `std/` (16 modul embedded)**:
  - `std/json.cz`: depth-aware root key scanner (menghindari shadowing kunci bersarang) + escape `\uXXXX`.
  - `std/tls.cz`: kontrak seragam *body-only* (`tls_get_body*`) lintas WinHTTP & OpenSSL + `WinHttpSetTimeouts` (`tls_get_raw_ipv4_ex` tetap tersedia di Linux).
  - `std/net.cz`: `net_set_timeout_ms` (`SO_RCVTIMEO`/`SO_SNDTIMEO`) + verifikasi DNS `tx_id`, `QR == 1`, dan `RCODE == 0` (`net_dns_parse_a_checked`, `net_dns_resolve_tx`).
  - `std/sqlite.cz`: binding berparameter anti SQL injection (`sql_bind_i64`, `sql_bind_text`, `sql_reset`, `sql_col_str`, `sql_errmsg`).
  - `std/fs.cz`: `fs_append`, `fs_delete`, `fs_mkdir`, `fs_file_size` lintas Win32 UTF-16 & inline syscall Linux (`unlinkat`/`mkdirat`/`lseek`).
  - `std/crypto.cz`: streaming `Sha256Ctx` (`sha256_init`/`update`/`final`) + `hmac_sha256` (RFC 2104 / FIPS 198-1, lulus vektor RFC 4231 #2).
  - `std/http.cz`: timeout socket & auto-follow redirect `301`/`302`/`303`/`307`/`308` (`http_get_ipv4_timeout`, `http_parse_location`, `http_get_ipv4_follow`).

### Architecture & CI (Wave 4 & 5)
- **Dekomposisi monolit**: memecah `direct_emit.c` (5,663 LOC) menjadi `direct_internal.h`, `direct_buf.c`, `direct_elf_dyn.c`, `direct_pe64.c`, `direct_elf_x64.c`, dan `direct_elf_arm64.c`; memisahkan `preview.c` (Windows) dan `preview_linux.c` (Linux). Tidak ada file `.c` > 2,200 LOC.
- **CI gate tunggal (`tests/verify_ci.ps1`)**: memvalidasi zero unsafe-C, zero `atoi()`, batas LOC, Zig `-Werror`, MSVC `/W4 /WX`, Linux GCC `-std=c11 -Wall -Wextra -Wpedantic -Werror`, serta ASan/LSan/UBSan (`cz test tests/golden` + `test_fuzz.c`).

## [3.5.0] - 2026-12-29

Rilis **Cz-lang v3.5.0 — DWARF v4 `.debug_line`, Native HTTPS/TLS (`std/tls.cz`) & HTTP Package Registry (`cz pkg fetch`)**: menutup tiga celah besar tersisa dengan implementasi murni tanpa ketergantungan eksternal — line table DWARF v4 penuh untuk `addr2line`/`readelf -wL`/`gdb`, klien HTTPS/TLS lintas OS (`winhttp.dll` Windows / `libssl.so.3` Linux), dan klien registry paket HTTP/direktori dengan verifikasi SHA-256 otomatis.

### Fitur Utama
- **DWARF v4 `.debug_abbrev`, `.debug_info` & `.debug_line` (`src/ir/{ir.h,ir_gen.c}`, `src/backend/direct_emit.c`)**:
  - Melacak nomor baris sumber (`IrInstr.line`) dan nama file (`IrModule.source_file`) langsung dari AST ke kedua emitter `--direct` (`linux-x64` & `linux-arm64`).
  - Memancarkan unit kompilasi DWARF v4 lengkap dengan ULEB128/SLEB128 sehingga `readelf -wL` & `addr2line -e <elf> -f <addr>` menampilkan nama file `.cz` dan baris sumber asli sambil mempertahankan `phnum=3` untuk binary statis.
- **Native HTTPS/TLS 1.2/1.3 (`std/tls.cz`, 16 modul embedded, `347,131 B`)**:
  - API lintas OS `tls_get_ipv4_ex` (plus `tls_get` / `tls_get_ex` di Windows), memakai `winhttp.dll` bawaan Windows dan `libssl.so.3` via dynamic `.so` FFI di Linux (dengan verifikasi sertifikat CA default aktif dan opsi dev `verify_cert: false` untuk loopback self-signed).
  - Terverifikasi live HTTPS loopback `HTTPS_TLS_OK` di Windows & Linux x64.
- **HTTP & Directory Package Registry (`src/driver/pkg.c`, `build.ps1`)**:
  - Menambah `cz pkg fetch <nama> --registry=<url_atau_dir> [--cache=.cz_cache]` menggunakan socket WinSock2/POSIX native, membaca `index.txt` (`nama|versi|sha256|rel_path`), memverifikasi FIPS 180-4 SHA-256 sebelum instalasi (menolak paket tamper dengan `CZ070`), serta memperbarui `cz.toml`.

## [3.4.0] - 2026-12-29

Rilis **Cz-lang v3.4.0 — UDP Sockets, DNS RFC 1035 Resolver, Native SQLite3 (`std/sqlite.cz`) & ELF64 `.symtab` Debug Symbols**: menambahkan resolusi DNS UDP zero-libc lintas OS, driver SQLite3 native tanpa dependensi eksternal (`winsqlite3.dll` Windows / `libsqlite3.so.0` Linux dynamic `.so`), serta tabel simbol ELF64 (`.text`, `.symtab`, `.strtab`, `.shstrtab`) pada kedua emitter `--direct` (`linux-x64` & `linux-arm64`).

### Fitur Utama
- **UDP Sockets & DNS Resolver RFC 1035 (`std/net.cz`, `pal/linux/`, `direct_emit.c`, `preview.c`)**:
  - Menambah syscall `cz_linux_sendto` (`x86-64=44`, `AArch64=206`) & `cz_linux_recvfrom` (`x86-64=45`, `AArch64=207`) plus Win32 `sendto`/`recvfrom`.
  - Menambah `net_udp_open`, `net_udp_sendto`, `net_udp_recvfrom`, `net_dns_build_query`, `net_dns_parse_a`, dan `net_dns_resolve_via` (teruji live loopback DNS di Windows, Linux x64, dan Linux ARM64 QEMU).
- **Driver SQLite3 Lintas OS (`std/sqlite.cz`, 15 modul embedded, `307,044 B`)**:
  - API: `sql_open`, `sql_close`, `sql_exec`, `sql_prepare`, `sql_step`, `sql_col_i64`, `sql_col_text`, `sql_finalize`.
  - Windows memakai `winsqlite3.dll` bawaan OS; Linux memakai `libsqlite3.so.0` melalui dynamic `.so` FFI `--direct` (teruji live `:memory:` `CREATE TABLE` + `INSERT` + `SELECT SUM(v)` = `42` di Windows & Linux x64).
- **ELF64 `.symtab` / `.strtab` / `.shstrtab` (`src/backend/direct_emit.c`)**:
  - `append_elf64_symtab()` menyertakan nama `_start` dan seluruh fungsi Cz-lang pada binary `--direct linux-x64` & `linux-arm64` sehingga `readelf -s` / `nm` / `objdump` langsung mengenali simbol asli (tetap mempertahankan `phnum=3` untuk binary statis).

## [3.3.0] - 2026-12-29

Rilis **Cz-lang v3.3.0 — Zero-Alloc `std/crypto.cz` (CRC32/FNV-1a/SHA-256), Full HTTP/1.1 Server+POST+Chunked & `net_parse_ipv4` / `fs_exists`**: memperluas pustaka standar embedded menjadi **14 modul** murni Cz-lang (zero-CRT, zero-malloc) serta menambah contoh server HTTP/1.1 JSON lintas OS (`examples/http_server.cz`).

### Fitur Utama
- **Modul Baru `std/crypto.cz` (14 modul embedded, `258,167 B`)**:
  - `crc32_ieee` (CRC-32 IEEE 802.3, vektor `"123456789"` = `0xCBF43926`), `fnv1a_64` (FNV-1a 64-bit), dan `sha256_hash` (FIPS 180-4 SHA-256, vektor `"abc"` terverifikasi lintas `win-x64`, `linux-x64`, dan `linux-arm64` QEMU).
- **Perluasan `std/http.cz` & Contoh `examples/http_server.cz`**:
  - Client: `http_post_json_ipv4`, `http_find_header_val`, `http_is_chunked`, `http_decode_chunked` (RFC 9112), serta refaktor `http_content_length`.
  - Server: `http_parse_req_line`, `http_build_response`, `http_send_response`.
  - `examples/http_server.cz`: server HTTP/1.1 zero-CRT melayani `GET /status` JSON & `POST /echo` (menghitung CRC32 body secara inkremental sampai `Content-Length` lengkap; teruji live di Windows, Linux x64, dan Linux ARM64 QEMU).
- **`std/net.cz` & `std/fs.cz`**:
  - `net_parse_ipv4(s, out)` untuk parsing IPv4 dotted-decimal tanpa libc.
  - `fs_exists(path)` lintas Windows (`CreateFileW`) dan Linux (`cz_linux_open`).

## [3.2.0] - 2026-12-29

Rilis **Cz-lang v3.2.0 — Zero-Alloc `std/http.cz`, `SO_REUSEADDR` Socket Parity, `\{`/`\}` Escapes & `str{ ptr, len }` Literal**: menambah klien HTTP/1.1 zero-allocation lintas OS (`win-x64`, `linux-x64`, `linux-arm64`), memperbaiki `TIME_WAIT` port reuse di `std/net.cz` (`cz_linux_setsockopt` / Win32 `setsockopt`), mendukung escape `\{` & `\}` di string literal sehingga JSON tidak wajib memakai `{{...}}`, serta mengizinkan konstruksi langsung `str{ ptr: ..., len: ... }`.

### Fitur Utama
- **Pustaka `std/http.cz` & Contoh `examples/http_client.cz` (13 modul embedded)**:
  - `http_build_get`, `http_build_post_json`, `http_send_raw`, `http_get_ipv4`, `http_status_code`, `http_body_offset`, `http_content_length` di atas `std.net` + `std.strbuf` (zero-CRT, zero-malloc).
  - Di-embed ke `src/driver/embedded_std.h` via `scripts/gen_embedded_std.ps1` (13 modul, 191.199 byte).
- **Dukungan `setsockopt` & `SO_REUSEADDR` (`std/net.cz`, `pal/linux/`, `direct_emit.c`, `preview.c`)**:
  - Menambah syscall `cz_linux_setsockopt` (`SYS_setsockopt=54` x86-64 / `208` AArch64) dan Win32 `setsockopt`, otomatis diaktifkan pada `net_tcp_listen()`.
  - Memastikan server `echo_srv.cz` bisa di-bind ulang seketika (`x64` → `arm64`) tanpa `errno=98 EADDRINUSE` (`TIME_WAIT`).
- **Escape `\{` & `\}` pada string literal (`src/frontend/{lexer.c,parser.c,czi_parser.c}`)**:
  - Literal JSON kini dapat ditulis `"\{\"ok\": true\}"` tanpa harus menggandakan kurung kurawal menjadi `{{...}}`.
- **Konstruksi `str{ ptr: ..., len: ... }` (`src/frontend/sema.c`, `src/ir/ir_gen.c`)**:
  - Mengizinkan slicing zero-copy dari buffer byte mentah ke tipe `str` (mis. body HTTP ke `std.json`).

## [3.1.0] - 2026-12-29

Rilis **Cz-lang v3.1.0 — Readable `.text`, Zero-Alloc `std/{arena,strbuf,json}`, Dynamic `tab`/`list` Direct-Emit & Linux X11 Timer Fix**: melengkapi pembacaan teks widget langsung dari logika Cz, memperkaya pustaka standar embedded tanpa alokasi heap, menghapus konstanta jumlah segmen `/3` & `&3` pada emitter direct UI, serta memperbaiki crash `SIGSEGV` pada GUI timer `linux-x64 --direct`.

### Fitur Utama
- **Readable `Window.widget.text` (`IR_UI_GET_TEXT`)**:
  - Frontend (`src/frontend/{ast.h,sema.c}`), IR (`src/ir/{ir.h,ir_gen.c}`), `pal/win/cz_ui_win.c`, `pal/linux/cz_ui_x11.c`, `src/driver/preview.c` (VM Windows & Linux), serta backend `emit_x64_win.c`, `emit_x64_linux.c`, `emit_arm64.c`, dan `direct_emit.c` (PE64, ELF64 x86-64, ELF64 AArch64) kini mendukung pembacaan `Window.widget.text` sebagai `str`.
- **Pustaka Standar Zero-Allocation Baru (12 modul embedded)**:
  - `std/arena.cz`: bump allocator linier (`Arena`, `arena_init`, `arena_align_up`, `arena_alloc`, `arena_reset`, `arena_remaining`).
  - `std/strbuf.cz`: string builder & formatter desimal/hex (`StrBuf`, `strbuf_init`, `strbuf_clear`, `strbuf_push_byte`, `strbuf_push_str`, `strbuf_push_u64`, `strbuf_push_i64`, `strbuf_push_hex_u8`, `strbuf_eq`).
  - `std/json.cz`: pembaca JSON flat zero-alloc (`json_find_key_val_pos`, `json_get_i64`, `json_get_bool`, `json_copy_str`).
  - Di-embed ke `src/driver/embedded_std.h` via `scripts/gen_embedded_std.ps1` (12 modul, 159.318 byte).
- **Dynamic `tab`/`list` Segment Count & Row Clamping (`src/backend/direct_emit.c`)**:
  - Menghapus hardcode `/3` & `&3` di PE64 Win32, ELF64 x86-64 X11, dan ELF64 AArch64 X11 dengan penghitungan pemisah `|`/`\n` dan clamp baris saat runtime.
- **Port Dinamis pada `examples/net_diag/main.cz`**:
  - Membaca port target langsung dari `parse_i64(NetDiag.inpPort.text)` (lulus loopback live Windows & Linux WSL).

### Perbaikan Bug
- **Fix `SIGSEGV` pada GUI timer `linux-x64 --direct` (`src/backend/direct_emit.c`)**: menghapus blok nyasar Win32 `SetTimer` / `FIX_LEA_UI_HWND` di emitter ELF64 x86-64 X11 (timer Linux sudah ditangani `SYS_poll`).
- **Fix loop count segmen `tab` pada `direct_emit.c`**: memperbaiki urutan branch `jb`→`pt_cnt`/`lt_cnt` agar menghitung seluruh karakter `|`/`\n` dengan benar tanpa loop berlebih.

## [3.0.0] - 2026-12-29

Rilis **Cz-lang v3.0.0 — Full Dynamic `.so` FFI Parity (x86-64 & AArch64) & Direct-Emit UI Highlighting**: menyamakan kemampuan dynamic linking `.so` tanpa linker eksternal ke target `linux-arm64 --direct` serta merapikan indikator visual aktif `tab` & `list` langsung di ketiga emitter machine-code (`win-x64`, `linux-x64`, `linux-arm64`).

### Fitur Utama
- **Dynamic `.so` FFI di `linux-arm64 --direct` (`src/backend/direct_emit.c`)**:
  - Ketika program `--target=linux-arm64` memanggil simbol `extern` non-syscall (mis. `libc.so.6`, `libm.so.6`), emitter otomatis menghasilkan ELF64 AArch64 dinamis 7-`phnum` (`PT_PHDR`, `PT_INTERP` `/lib/ld-linux-aarch64.so.1`, `PT_LOAD` page-0/RX/R/RW, `PT_DYNAMIC`, `.dynstr`, `.dynsym`, SysV `.hash`, `.rela` `R_AARCH64_GLOB_DAT (1025)`, `.got`, trampoline PLT 12-byte `adrp x16; ldr x16, [x16, #off]; br x16`, `DF_1_NOW`).
  - Memfilter simbol yang benar-benar dipakai (`ext_used[256]`) sehingga binary yang hanya memakai `cz_linux_*` syscall tetap murni static zero-libc 3-`phnum`.
- **Indikator Visual Aktif `tab` & `list` di `direct_emit.c`**:
  - Menambah garis aksen bawah segmen aktif untuk widget `tab` dan penanda baris aktif untuk widget `list` langsung di PE64 Win32, ELF64 x86-64 X11, dan ELF64 AArch64 X11 (selaras dengan `pal/` dan `preview.c`).

## [2.9.0] - 2026-12-29

Rilis **Cz-lang v2.9.0 — Ergonomic Buffers, Interactive GUI Controls, Timers & Real-World NetDiag**: menambal seluruh temuan ergonomi dan paritas runtime saat membangun aplikasi jaringan nyata pertama (`examples/net_diag/`).

### Fitur Utama
- **Array Literals & Raw Pointer Indexing (`src/frontend/{ast.h,parser.c,lower_v2.c,sema.c}`, `src/ir/ir_gen.c`)**:
  - Mendukung literal array `[e0, e1, ...]` dan sintaks pengulangan `[val; N]` (optimasi zero-init otomatis untuk `[0; N]`).
  - Mendukung indexing baca/tulis pada pointer bertipe `*T` (`buf[i]`), menghilangkan kebutuhan wrapper struct untuk buffer stack/FFI.
- **Interaksi Penuh Widget Lanjutan, `.value`, `.change` & `Window.timer`**:
  - Frontend/IR: `Window.widget.value` (`IR_UI_GET_VALUE`, `IR_UI_SET_VALUE`), event `on Window.widget.change`, serta `on Window.timer` dengan atribut `tick: <ms>` pada `window`.
  - `pal/win/cz_ui_win.c` & `pal/linux/cz_ui_x11.c`: drag `slider`, segmen `tab` (`|`), pilih mouse/panah `list` (`|`), edit multiline `Enter` pada `textarea`, plus **`cz_linux_poll`** (`SYS_poll=7` x86-64 / `SYS_ppoll=73` AArch64) untuk event loop timer X11 zero-libc.
  - `src/driver/preview.c`: interaksi penuh Windows (`WM_TIMER`) & Linux (`poll()`), serta perbaikan `lvm_call_extern()` agar menyambungkan syscall `socket`, `connect`, `bind`, `listen`, `accept`, `clock_gettime`, `nanosleep`, dan `poll`.
  - `src/backend/{direct_emit.c,emit_x64_win.c,emit_x64_linux.c,emit_arm64.c}`: paritas `tick:`, `SetTimer`/`WM_TIMER`/`SYS_poll`/`SYS_ppoll`, hit-test `slider`/`tab`/`list`/`textarea`, dan `Enter` → `\n` pada `KeyPress`/`WM_CHAR`.
- **Aplikasi Referensi Nyata `examples/net_diag/`**: `main.czi`, `main.cz`, dan `echo_srv.cz` — utilitas TCP loopback + Hex Inspector zero-CRT (lulus loopback live Windows & Linux WSL, build `win-x64`, `linux-x64`, `linux-arm64`).

## [2.8.0] - 2026-12-29

Rilis **Cz-lang v2.8.0 — Dynamic `.so` FFI, Complete Widget Suite & Native `linux-arm64` Distribution**: menutup seluruh tiga catatan tersisa dari v2.7.0 — pemuatan dinamis `.so` pada ELF64 x86-64 `--direct` tanpa `ld`/`gcc`/`zig`, penambahan widget `textarea`, `tab`, dan `list` sekaligus sinkronisasi penuh ke `cz design`, serta paket rilis native `linux-arm64.tar.gz` terverifikasi `qemu-aarch64`.

### Fitur Utama
- **Dynamic `.so` FFI di Linux `--direct` (`src/backend/direct_emit.c`)**:
  - Ketika program `--target=linux-x64` memanggil simbol `extern` non-syscall (misalnya `extern "libc.so.6" fn puts`, `strlen`, `fflush`, atau `extern "libm.so.6" fn sqrt`), emitter langsung menghasilkan ELF64 dinamis standar (`PT_PHDR`, `PT_INTERP`, `PT_LOAD` page-0/RX/R/RW, `PT_DYNAMIC`, `.dynstr`, `.dynsym`, SysV `.hash`, `.rela`, `.got`, trampoline PLT 6-byte `FF 25`, `DF_1_NOW`) tanpa linker eksternal.
  - Program yang hanya memakai `cz_linux_*` syscall (termasuk `std.sys`) tetap menghasilkan static zero-libc ELF64 3-`PT_LOAD` (~12 KB) — simbol `extern` yang tidak dipakai (seperti stub `ExitProcess` bawaan IR) tidak pernah mencemari `DT_NEEDED`.
- **Widget Lanjutan `textarea`, `tab`, `list` & Sinkronisasi `cz design`**:
  - Menambah `UI_NODE_TEXTAREA = 9`, `UI_NODE_TAB = 10`, `UI_NODE_LIST = 11` pada `std/ui.cz` (re-embedded ke `src/driver/embedded_std.h`), `pal/win/cz_ui_win.c`, `pal/linux/cz_ui_x11.c`, `src/driver/preview.c` (Windows & Linux), `src/backend/direct_emit.c` (Win32, Linux x64, Linux ARM64), `src/driver/lsp.c`, dan `editors/vscode/syntaxes/cz.tmLanguage.json`.
  - Menyinkronkan seluruh widget `progress`, `slider`, `textarea`, `tab`, dan `list` (render, tinggi layout, import & serialize round-trip `value:`) ke `src/driver/design.c` jalur Windows (`DZ_*`) maupun Linux (`LX_*`).
- **Paket Rilis Native `linux-arm64` (`scripts/package_linux.ps1`)**:
  - Cross-compile compiler `cz` ke `aarch64-linux-musl` (`zig cc -std=c11 -Wall -Wextra -Wpedantic -Werror -O2`), uji eksekusi via `qemu-aarch64`, dan kemas menjadi `dist/cz-lang-v2.8.0-linux-arm64.tar.gz` mendampingi `linux-x64.tar.gz` dan `win-x64.zip`.

## [2.7.0] - 2026-12-29

Rilis **Cz-lang v2.7.0 — Ecosystem, Real-World App, Fuzz Hardening & Linux Release**: memperluas standard library (`std/math`, `std/time`, `std/fmt`, `std/net` di-embed ke binary tunggal), menambah widget `progress` & `slider` lintas seluruh runtime GUI, membangun aplikasi nyata `examples/serial_monitor/`, menambahkan fuzzer C11 (10.000 kasus acak), ekstensi VS Code, GitHub Actions CI, dan script paket rilis Linux.

### Fitur Utama
- **Standard Library Lanjutan (Embedded di `cz.exe`)**:
  - `std/math.cz`: `abs`/`min`/`max`/`clamp` (`i64`/`f64`), `sqrt_f64` (Newton-Raphson IEEE-754), `pow_i64`, `gcd_i64`, `lerp_f64`.
  - `std/time.cz`: `time_now_ms`/`time_now_us`/`time_sleep_ms` (`QueryPerformanceCounter`/`Sleep` di Windows; `clock_gettime`/`nanosleep` syscall di Linux x64 & ARM64).
  - `std/fmt.cz`: `str_eq`, `str_starts_with`, `str_find_byte`, `parse_i64`, `fmt_u32_hex`.
  - `std/net.cz`: TCP/IPv4 zero-libc (`ws2_32.dll` di Windows; syscall `socket`/`connect`/`bind`/`listen`/`accept`/`read`/`write`/`close` di Linux x64 & ARM64).
- **Widget UI Baru `progress` & `slider`**: didukung penuh pada `std/ui.cz`, `pal/win/cz_ui_win.c`, `pal/linux/cz_ui_x11.c`, `src/driver/preview.c` (Windows & Linux), serta `src/backend/direct_emit.c` (Win32, Linux x64, Linux ARM64).
- **Aplikasi Referensi Nyata (`examples/serial_monitor/{main.czi,main.cz}`)**: *Serial Monitor GUI* lintas platform dengan input port, tombol connect/clear, progress buffer, checkbox auto-scroll, dan validasi checksum XOR.
- **Fuzz Hardening (`tests/test_fuzz.c`)**: 10.000 iterasi acak (5.000 `*.cz` + 5.000 `*.czi`) terhadap lexer, parser, sema, dan `czi_parser` tanpa crash.
- **Ekosistem & Otomasi**: ekstensi VS Code (`editors/vscode/`), GitHub Actions CI (`.github/workflows/ci.yml`), serta script packaging Linux (`scripts/package_linux.ps1` → `dist/cz-lang-v2.7.0-linux-x64.tar.gz`).

## [2.6.0] - 2026-12-29

Rilis **Cz-lang v2.6.0 — True Single-Binary Self-Contained Toolchain**: menjadikan satu file `cz.exe` benar-benar mandiri secara default di seluruh jalur utama — tanpa flag `--direct`, tanpa folder `std/` eksternal, tanpa NASM/MSVC/`zig`/`ld`, dilengkapi `regalloc --opt=1` di emitter langsung, input keyboard X11 `--direct`, mini-assembler ARM64 yang diperluas, serta emitter PE64 langsung di `compiler/cz_bootstrap.cz`.

### Fitur Utama
- **Default `--direct` (`src/main.c`)**: `cz build` dan `cz run` kini default memakai `ASM_TOOL_DIRECT` untuk `win-x64`, `linux-x64`, dan `linux-arm64` (opsi `--asm=nasm|ml64` tetap tersedia untuk inspeksi assembly eksternal).
- **Embedded `std/` (`scripts/gen_embedded_std.ps1`, `src/driver/embedded_std.h`, `src/driver/build.c`, `src/driver/preview.c`)**: kelima modul `std/*.cz` (`device`, `fs`, `mem`, `sys`, `ui`) di-embed langsung ke binary compiler sebagai fallback otomatis bila folder `std/` tidak ada di disk — cukup 1 file `cz.exe` untuk kompilasi maupun `cz preview`.
- **Linear-Scan Regalloc di `direct_emit` (`src/backend/direct_emit.c`)**: integrasi `regalloc_linear_scan_n` pada `--opt=1` (x64 `rbx, r12–r15`; ARM64 `x19–x28`, aman terhadap fungsi berisi `IR_ASM`), termasuk perbaikan `em_load_rcx_keep_rax` untuk instruksi `IR_INDEX_PTR`/`IR_STORE`.
- **X11 `KeyPress` Input Editing & Extended ARM64 Mini-Asm (`src/backend/direct_emit.c`)**: paritas fokus + ketik/hapus ASCII (`ShiftMask` + `Backspace`) pada kontrol `input` di GUI X11 `--direct` (x86-64 & AArch64), serta dukungan `mov`/`add`/`sub`/`db`/`.byte`/`.inst`/`.word` pada mini-assembler AArch64.
- **Zero-Tool Direct PE64 di `compiler/cz_bootstrap.cz` (`tests/verify_bootstrap.ps1`)**: `cz_bootstrap` kini menghasilkan `.exe` PE64 langsung bila output berakhiran `.exe` tanpa `ml64.exe` maupun `link.exe`, dan terbukti reproducible bit-for-bit (`stage2_direct.exe == stage3_direct.exe`).

## [2.5.0] - 2026-12-29

Rilis **Cz-lang v2.5.0 — Complete Cross-Target & Self-Hosting Parity**: menutup seluruh tiga catatan cakupan tersisa dari v2.4.0 — contoh `examples/hello.cz` lintas OS (`use std.sys`), emitter langsung ELF64 AArch64 (`--direct --target=linux-arm64`) termasuk GUI X11 `*.czi` zero-`libX11`, serta payload `enum` (tagged union + destructuring `match`) dan validator deklaratif `*.czi` (`CZ013`/`CZ041`) di `compiler/cz_bootstrap.cz`.

### Fitur Utama
- **Cross-OS `examples/hello.cz` (`examples/hello.cz`)**: beralih dari Win32 `kernel32.dll!WriteFile` langsung ke `use std.sys` + `sys.println("Halo dari Cz-lang!")`, berjalan identik pada Windows (`--direct`, `preview`, NASM/ml64), Linux x86-64 (`--direct`, `preview`), dan Linux AArch64 (`--direct` via `qemu-aarch64`).
- **Direct ELF64 AArch64 Emitter (`src/backend/direct_emit.{h,c}`, `src/driver/build.c`)**:
  - `direct_emit_elf64_arm64` menghasilkan static ELF64 `EM_AARCH64 (183)` tiga segmen (`PT_LOAD` RX/R/RW) langsung dari IR tanpa toolchain eksternal.
  - Mendukung raw syscall `svc #0`, globals, `IR_FMT_*` (signed/unsigned/bool), `f32`/`f64`, AAPCS64 mixed GPR+FP ABI (termasuk stack spill `> 8` argumen), return agregat `sret`, mini-assembler AArch64 (`nop`, `ret`, `svc #0`, `brk #0`, `isb`, `dsb sy`, `dmb sy`, `wfi`, `wfe`, `yield`), serta zero-`libX11` AArch64 X11 GUI `*.czi` (`ui_counter`: `14,024 B`, `ui_form`: `14,032 B`, `main.czi`: `14,016 B`).
  - Memperbaiki bug `db_pad_to(&rw, 8u)` pada emit ELF64 untuk modul `.czi` murni tanpa global (`rw.len == 0`).
- **Self-Hosting Payload `enum` & Validator `*.czi` (`compiler/cz_bootstrap.cz`, `tests/verify_bootstrap.ps1`)**:
  - Payload `enum` (tagged union 24B: tag `i32` di `+0`, payload di `+8`/`+16`, hingga 2 payload scalar/pointer per varian), konstruksi `Enum.Variant(e1, e2)`, dan destructuring `match`.
  - Validator deklaratif `*.czi` langsung di binary bootstrap (`TK_COLOR` `#rrggbb`/`#rrggbbaa`, penolakan keyword imperatif `CZ013`, penolakan `id:` duplikat `CZ041`).
  - Kapasitas arena `VirtualAlloc` diperbesar (`TOK_CAP = 65536`, `AST_CAP = 32768`, `IR_INST_CAP = 131072`, `IR_SLOT_CAP = 65536`); 3-stage bootstrap tetap identik bit-for-bit (`stage2 == stage3`).

## [2.4.0] - 2026-12-29

Rilis **Cz-lang v2.4.0 — Full Cross-Platform Reach**: menutup seluruh 3 area yang tersisa dari v2.3.0 — `cz preview` native di Linux (IR VM + raw syscall + X11 core protocol zero-`libX11`), emitter langsung `--direct --target=linux-x64` untuk GUI X11 `*.czi` (ELF64 ~14 KB tanpa `zig`/`nasm`/`ld`/`cz_ui_x11.c`), serta dukungan `f64` SSE2 end-to-end dengan konverter IEEE-754 integer murni di `compiler/cz_bootstrap.cz`.

### Fitur Utama
- **Native Linux `cz preview` (`src/driver/preview.c`)**:
  - IR VM lengkap di Linux dengan shim syscall mentah (`read`, `write`, `open`, `close`, `mmap`, `munmap`, `exit`) sehingga program CLI `std.sys`/`std.fs` berjalan langsung tanpa kompilasi ke `.elf`.
  - Mode `--headless-test` (`PREVIEW_OK:platform=linux,nodes=8,handlers=3`) untuk pengujian UI otomatis.
  - Live UI previewer X11 core protocol v11 zero-`libX11` (`AF_UNIX /tmp/.X11-unix/X0` + `MIT-MAGIC-COOKIE-1` Xauthority), input fokus/ketik, checkbox, tombol klik, dan `WM_DELETE_WINDOW`.
- **Direct ELF64 Linux X11 GUI (`src/backend/direct_emit.c`)**:
  - `--direct --target=linux-x64` kini mengemit static ELF64 X11 mandiri untuk `*.czi` dan `*.cz` + `*.czi` (`ui_counter`: `14,024 B`, `ui_form`: `14,032 B`, `main.czi`: `14,016 B`) — zero `zig`, `nasm`, `ld`, `cz_ui_x11.c`, `libX11`, dan `libc`.
  - Mendukung `MIT-MAGIC-COOKIE-1` `/tmp/.Xauthority`, drain setup buffer >4 KB (WSLg `:0`), `Expose`, `ButtonRelease` hit-test, checkbox toggle, `on_load`, `IR_UI_SET_TEXT`, dan `IR_UI_MARK_DIRTY`.
- **Self-Hosting `f64` SSE2 Support (`compiler/cz_bootstrap.cz`, `tests/verify_bootstrap.ps1`)**:
  - Menambah token `TK_FLOAT`, `ND_FLOAT`, `TY_F64 = 15`, konverter IEEE-754 binary64 integer murni (`bt_parse_f64_bits`, bebas libm & deterministik lintas stage), IR `IR_FADD`..`IR_FGE`/`IR_ITOF`/`IR_FTOI`/`IR_FNEG`, serta emitter SSE2 (`addsd`/`subsd`/`mulsd`/`divsd`/`ucomisd`/`cvtsi2sd`/`cvttsd2si`) dan MS x64 `XMM0–XMM3` ABI penuh.
  - Reproducible 3-stage bootstrap tetap identik bit-for-bit (`stage2 == stage3`).

## [2.3.0] - 2026-12-29

Rilis **Cz-lang v2.3.0 — Comprehensive Correctness & Cross-Platform Parity**: menyelesaikan audit menyeluruh seluruh 20 file C11 compiler (Windows Zig, MSVC, dan Linux GCC `-Werror`), memperbaiki bug ABI campuran GPR/XMM SysV di `--direct`, menambah guard-page stack probe Windows (>= 4096 B) di kedua backend x64, mengaktifkan named arguments, memperluas mini-assembler `IR_ASM` ke seluruh 16 GPR x86-64, menambah edit `input` (`WM_CHAR` + focus) pada GUI `--direct`, serta mengaktifkan `cz test` native di Linux.

### Fitur & Perbaikan Utama
- **Named Arguments (`src/frontend/sema.{h,c}`)**: mendukung pemanggilan bernama penuh (`sub3(c: 3, a: 1, b: 2)`) maupun campuran posisional-lalu-bernama (`sub3(4, c: 6, b: 5)`) dengan reordering in-place sebelum lowering IR (otomatis didukung semua backend + `--direct` + `preview`). Menolak nama ganda, nama tidak dikenal, atau posisional setelah bernama dengan `error[CZ024]`.
- **Windows Guard-Page Stack Probe (`src/backend/emit_x64_win.c`, `src/backend/direct_emit.c`)**: memancarkan probe halaman 4 KB otomatis (`sub rsp, 4096; test [rsp], rax`) saat frame >= 4096 B sehingga array lokal besar (mis. `[8192]u8`) tidak crash `STATUS_STACK_OVERFLOW`.
- **Perbaikan SysV AMD64 Mixed GPR/XMM ABI (`src/backend/direct_emit.c`)**: memisahkan counter `gpr` dan `xmm` pada prolog fungsi dan `IR_CALL`/`IR_EXTERN_CALL` untuk target `linux-x64` sehingga `fn mix(a: i32, x: f64, b: i32, y: f64)` mengikuti ABI SysV dengan tepat.
- **Full 16-GPR Mini-Assembler (`src/backend/direct_emit.c`)**: memperluas `IR_ASM` ke seluruh 16 register (`rax..r15`, `eax..r15d`): `mov r, imm/r`, `add/sub/xor/and/or/cmp/test`, `imul`, `shl/shr/sar` (`cl`/imm), `neg/not/inc/dec`, `push/pop`, `xchg`, `bswap`, `cqo/cdq`, serta `db`.
- **Interactive `input` Focus & `WM_CHAR` di Direct PE64 GUI (`src/backend/direct_emit.c`)**: melacak `ui_focus_idx` di `.bss` (0 byte di disk) sehingga widget `input` bisa diklik dan diketik/hapus (ASCII + Backspace) secara live di binary GUI `--direct`.
- **Native Linux Compiler Clean (`-Werror`) & `cz test` (`src/driver/build.c`, `src/driver/pkg.c`)**: seluruh 20 file C11 kini lulus kompilasi native Linux `gcc -std=c11 -Wall -Wextra -Wpedantic -Werror`, dan `cz test tests/golden` berjalan native di Linux menggunakan emitter `--direct` (`4/4` lulus tanpa tool eksternal).

## [2.2.0] - 2026-12-29

Rilis **Cz-lang v2.2.0 — Zero Major Gaps**: menutup seluruh 4 keterbatasan yang tersisa dari v2.1.0 (LIFO `defer` + `enum` di compiler mandiri, `--direct` `IR_FMT_*`/`IR_ASM`/global/Win32 GUI `*.czi`, multi-yield `async`/`await` state machine dengan round-robin interleaving, serta GUI X11 interaktif zero-`libX11` untuk `cz design` di Linux).

### Fitur Utama
- **Self-Hosting LIFO `defer` & `enum` (`compiler/cz_bootstrap.cz`, `tests/verify_bootstrap.ps1`)**:
  - Eksekusi `defer` LIFO penuh saat keluar blok, `return` (setelah evaluasi nilai balik), `break`, dan `continue`.
  - Deklarasi `enum` dan ekspresi `Enum.Variant` di frontend, sema, dan lowering IR.
  - Perbaikan *sign/zero-extension* di `em_ld`/`em_ld_rcx` agar load slot sub-64-bit (`i32` negatif, `i8`/`i16`/`u8`/`u16`/`u32`) tidak korup ketika `IR_STORE_PTR` menulis tepat 4 byte.
  - Reproducible 3-stage bootstrap tetap identik bit-for-bit (`stage2 == stage3`).
- **Direct Machine-Code Emitter v2.2 (`src/backend/direct_emit.c`)**:
  - **String Interpolation & Globals (`IR_FMT_*`, `IR_LOAD_GLOBAL`/`STORE_GLOBAL`/`ADDR_GLOBAL`)**: stub x86-64 internal `cz_rt_fmt_*` (signed, unsigned, bool, ring buffer 16 KB) dan segmen RW/BSS untuk PE64 (`.bss` 0 byte di disk) serta ELF64 (`PT_LOAD 3`).
  - **Mini-Assembler x86-64 (`IR_ASM`)**: mendukung instruksi inti (`nop`, `ret`, `syscall`, `cpuid`, `rdtsc`, `pause`, `cli`/`sti`/`hlt`, fence, `int3`, `ud2`, `clc`/`stc`/`cld`/`std`, `push`/`pop`/`xor`/`mov`/`add`/`sub` rax/eax/rcx/ecx/rdx/edx, serta `db`) langsung tanpa assembler eksternal.
  - **Direct PE64 Win32 GUI (`*.czi`, `SUBSYSTEM_WINDOWS = 2`)**: import table `user32.dll` + `gdi32.dll` + `kernel32.dll`, layout `column`/`row`/`label`/`button`/`input`/`checkbox`, render `WM_PAINT`, hit-test `WM_LBUTTONUP`, `on_load`, `IR_UI_SET_TEXT`, dan `IR_UI_MARK_DIRTY` tanpa `ml64`/`link`/`zig`/`cz_ui_win.obj` (`ui_counter`: `6,656 B`, `main.czi` saja: `5,632 B`, ASLR-safe tanpa `.reloc`).
- **Multi-Yield `async`/`await` State Machine (`src/frontend/lower_v2.c`)**:
  - Memecah body `async fn` pada setiap statement `await` (`let`, assignment, expression, `return`) menjadi state bernomor (`state_idx = 0, 1, ..., M`).
  - Mengangkat (*hoist*) parameter, local `let`/`var`, dan frame inner task (`__sub_k`) ke `foo__Frame`; mengembalikan `false` pada setiap tick suspensi dan `true` hanya saat selesai. Teruji round-robin cooperative interleaving (`ticks=3 log=121212 r1=32 r2=34`).
  - Menghilangkan warning `CZ101` (unreachable) palsu saat segmen akhir sudah diakhiri `return`.
- **Interactive Linux X11 `cz design` (`src/driver/design.c`)**:
  - Implementasi penuh protokol inti X11 v11 zero-`libX11` di Linux (`AF_UNIX /tmp/.X11-unix/X0` + `MIT-MAGIC-COOKIE-1` Xauthority), toolbar (`+Label`/`+Btn`/`+Input`/`+Check`/`Up`/`Down`/`Del`/`Theme`/`Undo`/`Save`), canvas interaktif, drag reorder, property inspector inline, shortcut `Ctrl+S`, dan round-trip `--headless-test`. Teruji kompilasi `gcc -std=c11 -Wall -Wextra -Wpedantic -Werror` dan window live di WSLg `:0`.

### Catatan Cakupan Jujur (Scope)
- `compiler/cz_bootstrap.cz` tetap compiler native minimal untuk integer/struct/enum/match/for-range/LIFO-`defer`/bitwise; `f64`, enum ber-payload, dan kompilasi UI `*.czi` tetap berada di compiler C11 utama (`cz.exe`).
- `--direct` mini-assembler mendukung instruksi x86-64 inti + `db` (menolak instruksi arbitrer lain dengan `CZ052`); UI `*.czi` pada `--direct` tersedia untuk Win32 PE64 (UI Linux X11 memakai runtime zero-libc `pal/linux/cz_ui_x11.c`).
- `async`/`await` menggunakan cooperative multi-yield state machine (`foo__Frame` + `foo__poll`) yang dapat dijadwalkan oleh executor round-robin userland (tanpa kernel epoll/IOCP threadpool bawaan).

## [2.1.0] - 2026-12-29

Rilis **Cz-lang v2.1.0 — Full Lowering & Self-Hosting Expansion**: menyelesaikan monomorphization generik penuh, validasi & dispatch `trait`/`impl`, cooperative async state-machine executor, dukungan SSE2 float/double di `--direct`, autentikasi Xauthority `MIT-MAGIC-COOKIE-1` di `cz_ui_x11.c`, fallback Linux pada `cz design`, serta `for..in`, `match`, dan parser `defer` di `compiler/cz_bootstrap.cz`.

### Fitur Utama
- **Pre-Sema Lowering v2.1 (`src/frontend/lower_v2.{h,c}`)**:
  - **Generic Monomorphization**: `fn id<T>(x: T) -> T` + `id<i32>(40)` / `id<i64>(100)` di-monomorphize menjadi `id__i32`/`id__i64` dengan AST cloning & substitusi `TypeRef` penuh.
  - **Trait / Impl Validation & Dispatch**: memvalidasi kelengkapan metode trait (`error[CZ060]` jika kurang) serta menurunkan metode `Type.method(...)` & `obj.method(...)` menjadi `Type__method(...)`.
  - **Async State-Machine Executor**: `async fn foo(params) -> T` menghasilkan `struct foo__Frame`, `fn foo__poll(f: *foo__Frame) -> bool`, `fn foo__body(...)`, dan wrapper `fn foo(...)` yang mem-poll frame secara kooperatif (dapat di-poll manual maupun via `await`).
- **Direct Emitter SSE2 Float/Double (`src/backend/direct_emit.c`)**: menambah opcode `IR_CONST_FLOAT`, `IR_ITOF`, `IR_FTOI`, `IR_FCAST`, `IR_FNEG`, `IR_FADD`/`FSUB`/`FMUL`/`FDIV`, `IR_FCMP_*`, serta argumen/return `XMM0–XMM3` tanpa tool eksternal.
- **Linux X11 `MIT-MAGIC-COOKIE-1` Auth (`pal/linux/cz_ui_x11.c`)**: membaca `~/.Xauthority`/`/tmp/.Xauthority`/`/root/.Xauthority` via raw `openat`/`read`/`close` (zero-libc) sebelum setup protokol X11; tetap kompatibel dengan WSLg `:0`.
- **Linux `cz design` Fallback (`src/driver/design.c`)**: mendukung `--headless-test` round-trip di luar Windows.
- **Paritas `compiler/cz_bootstrap.cz`**: menambah `for x in a..b`, `match`, dan parser `defer`, tetap reproducible bit-for-bit (`stage2 == stage3`).

### Perbaikan
- **Speculative Generic Call Parsing (`src/frontend/parser.c`)**: menyembunyikan diagnostik & melakukan rollback `p->panic`/`diags` saat memindai `<...>` pada ekspresi perbandingan seperti `v < 0 && v >= -4095`.
- **Isolasi `Param.sym_id` di `lower_async_fn`**: mengkloning array `Param` untuk `foo__body` agar tidak berbagi `sym_id` dengan wrapper `foo`.

### Catatan Batasan Tersisa (Transparan)
- `defer` di `cz_bootstrap.cz` baru diparse (belum menjalankan LIFO block otomatis); `enum` ber-payload, `float`, dan UI `*.czi` tetap hanya di compiler C11 (`cz.exe`).
- `--direct` belum mendukung `IR_ASM`, `IR_FMT_*`, atau UI `*.czi` (menolak rapi dengan `CZ052`).
- `async` executor memakai cooperative frame `foo__Frame` + `foo__poll` (1-state body); belum ada OS event-loop/epoll/IOCP scheduler atau multi-yield di dalam satu fungsi.
- `cz design` menyediakan GUI interaktif di Windows (Win32/GDI) dan mode validasi `--headless-test` di Linux.

## [2.0.0] - 2026-12-29

Rilis mayor **Cz-lang v2.0.0 — Full Ecosystem & Zero-Limit Architecture**: menghapus seluruh batasan utama roadmap v1.x (XMM FFI, register allocator ARM64, UI native Linux X11 zero-libc, visual form designer dua arah, emitter PE64/ELF64 langsung tanpa tool eksternal, paritas bitwise self-hosting, fondasi syntax v2.0, LSP server, dan package manager lokal SHA-256).

### Fitur Utama
- **XMM Float/Double FFI Trampoline (`src/driver/preview.c`)**: trampoline W^X MS x64 ABI (hingga 16 argumen), menyalin `args[0..3]` ke GPR & `XMM0–XMM3` dan menangkap nilai balik `RAX`/`XMM0`. Teruji live terhadap `ucrtbase.dll` (`sqrt`, `pow`, `ldexp`, `fmaf`).
- **ARM64 Linear-Scan Register Allocator (`src/backend/regalloc.{h,c}`, `emit_arm64.c`)**: alokasi hingga 10 register callee-saved AArch64 (`x19–x28`). Referensi stack loop turun dari `46 -> 10` (`--opt=0` → `--opt=1`), teruji live di `qemu-aarch64`.
- **Zero-libc Native Linux X11 UI Runtime (`pal/linux/cz_ui_x11.c`, `emit_x64_linux.c`, `emit_arm64.c`)**: protokol inti X11 langsung lewat `AF_UNIX` (`/tmp/.X11-unix/X0`) menggunakan syscall mentah (`socket`/`connect` ditambahkan ke `cz_sys_linux.S` & `cz_sys_arm64.S`). ABI identik 48-byte dengan Win32 `cz_ui_win.c`, bebas `libX11`/GTK/Qt/libc. Menghapus error `CZ051` di `linux-x64` (`50,224 B`) & `linux-arm64` (`52,792 B`). Teruji koneksi & event loop live pada WSLg `:0`.
- **Two-Way Visual Form Designer (`cz design`, `src/driver/design.{h,c}`)**: editor visual Win32/GDI dengan toolbar (`+Label`, `+Btn`, `+Input`, `+Check`, `Up`, `Down`, `Del`, `Theme`, `Undo`, `Save`), drag reorder, property inspector inline, shortcut `Ctrl+S`/`Ctrl+Z`/`Del`, dan serialisasi round-trip bersih ke `*.czi` (`--headless-test`).
- **Direct PE64 & ELF64 Machine-Code Emitter (`--direct` / `--asm=direct`, `src/backend/direct_emit.{h,c}`)**: menghasilkan `direct_hello.exe` (`1,536 B` PE64) dan `direct_cf.elf` (`8,193 B` ELF64) langsung dari IR tanpa `ml64`, `link`, `nasm`, atau `zig`.
- **Paritas Self-Hosting (`compiler/cz_bootstrap.cz`)**: operator bitwise lengkap (`&`, `|`, `^`, `~`, `<<`, `>>`) lulus 3-stage reproducible bootstrap (`stage2 == stage3` bit-for-bit).
- **Fondasi v2.0 (Generics, Traits, Async/Await, LSP, Package Manager)**:
  - Grammar & frontend (`lexer.{h,c}`, `ast.h`, `parser.c`, `sema.c`, `ir_gen.c`): `trait`, `impl ... for`, `async fn`, `await`, dan `fn name<T>(...)` / `name<T>(...)`.
  - **LSP Server (`cz lsp`, `src/driver/lsp.{h,c}`)**: JSON-RPC 2.0 `Content-Length` stdio (`initialize`, `didOpen`/`didChange`/`didSave` diagnostics `CZxxx`, `documentSymbol`, `completion`, `hover`, `definition`, `shutdown`).
  - **Package Manager (`cz pkg`, `src/driver/pkg.{h,c}`)**: `add`/`list`/`lock`/`verify` berbasis `cz.toml` + `cz.lock` dengan implementasi SHA-256 murni C11 (FIPS 180-4, zero dependency).

### Perbaikan & Audit
- **Keamanan String MSVC `/W4 /WX`**: mengganti seluruh `strcpy` di `direct_emit.c` dan `lsp.c` dengan `memcpy`/`snprintf` berbatas ukuran.
- **Hardening Parser**: menambah *forward-progress guard* di `parse_program_for_target` (`src/frontend/parser.c`) mencegah infinite loop pada input rusak.
- **Linux X11 Setup Buffer**: menangani handshake X11 WSLg > 4 KB dengan buffer 16 KB + drain sink.
- **Linux Zero-libc Cross-Compile**: menambahkan `-O2 -fno-sanitize=undefined` di `src/driver/build.c` agar runtime `cz_ui_x11.c` bebas simbol `__ubsan_*`.

### Catatan Batasan yang Jujur
- `trait`/`impl`, `async/await`, dan parameter tipe `<T>` sudah diterima secara sintaksis & menurunkan `await` secara sinkron (belum ada monomorphization penuh atau async state-machine executor non-blocking).
- `--direct` mendukung subset integer/pointer/struct/string/branch/loop/call/syscall (belum mendukung float, `IR_ASM`, `IR_FMT_*`, atau UI `*.czi`).
- `cz_ui_x11.c` terhubung ke `/tmp/.X11-unix/X0` tanpa autentikasi `MIT-MAGIC-COOKIE-1` dan memakai bitmap font X11 default.
- `cz design` saat ini berjalan di Windows (Win32/GDI).

## [1.1.0] - 2026-12-29

Rilis **Live Preview & Zero-Limit Runtime**: jalankan UI maupun CLI langsung di memori tanpa kompilasi `.exe`, FFI DLL Win32 dinamis, batas preview dinamis, serta kontrol interaktif `input` dan `checkbox`.

### Fitur Baru
- **Live UI Previewer (`cz preview`)**: IR bytecode VM in-memory dengan window native Win32/GDI, hot-reload otomatis (250 ms) & `F5`, serta flag `--headless-test` untuk CI.
- **Dynamic Win32 DLL FFI di `cz preview`**: resolusi runtime `LoadLibraryA` + `GetProcAddress` (cached), dukungan hingga 12 argumen integer/pointer MS x64 ABI, dan intersepsi aman `ExitProcess`.
- **Mode CLI Tanpa `.exe`**: `cz preview <file.cz>` (contoh: `cz preview examples/hello.cz`) mengeksekusi `fn main()` langsung di memori dengan panggilan FFI Win32 live.
- **Kapasitas Dinamis di `preview.c`**: alokasi tumbuh dinamis untuk `nodes`, `files`, `cargs`, dan `fmt_buf` (mulai 64 KB); batas langkah eksekusi 500k dihapus; `PV_MAX_CALLS` dinaikkan ke 256 dan `PV_TEXT_CAP` ke 512.
- **Widget `input` & `checkbox` End-to-End**: dukungan penuh di `pal/win/cz_ui_win.c` (`CZ_UI_MAX_NODES` 256, `CZ_UI_TEXT_CAP` 512), `emit_x64_win.c`, `preview.c`, dan `std/ui.cz`, plus demo baru `examples/ui_form/{main.czi,main.cz}`.

### Perbaikan
- **Zero-CRT MSVC `pal/win/cz_ui_win.c`**: menyatukan buffer stack `wchar_t wbuf` di `paint_ui` (menghindari `__chkstk`) dan memakai `cz_zero_bytes` berbasis `volatile` di `cz_ui_run` (menghindari intrinsik `memset` pada `/O2 /GS- /Zl`).

### Pengujian & Paket
- **146/146 lulus** pada Zig (`-Werror`) dan MSVC (`/W4 /WX`), termasuk verifikasi live FFI CLI (`examples/hello.cz`) serta preview & native build `examples/ui_form/main.cz`.
- Ukuran PE64 GUI *zero-CRT* (`counter_standalone.exe` / `counter_bound.exe`): MSVC `11,264 B` / `12,288 B`; Zig `13,824 B` / `14,848 B`.

## [1.0.0] - 2026-12-29

Rilis publik perdana **Cz-lang** dengan disiplin 2 ekstensi (`*.cz` & `*.czi`), compiler bootstrap C11 *zero-dependency*, backend lintas arsitektur (*zero-CRT*), dan bukti *3-stage reproducible self-hosting*.

### Fitur Utama
- **Inti Bahasa (`*.cz`)**: tipe eksplisit `i8..u64`, `isize`/`usize`, `f32`/`f64`, `bool`, `str`, `ptr`/`*T`, `[N]T`, `[]T`, `?T`, `Option<T>`, `Result<T, E>`, `struct`, `packed struct`, `sizeof`, `enum` + `match` menyeluruh (`CZ033`), `defer` LIFO, `for .. in`, interpolasi string `"{expr}"`, auto-deref `p.field` pada `*Struct`, inline `asm { ... }`, modul `use`, dan `#if target.os/arch`.
- **UI Deklaratif Murni (`*.czi`)**: *design-first* bebas logika imperatif (`CZ013`), ID unik (`CZ041`), event opsional (`warn[CZ104]`), `state` reaktif, mode CLI/GUI/hibrida otomatis, serta runtime native Win32/GDI *zero-CRT* (`pal/win/cz_ui_win.c`).
- **Multi-Target & Optimasi**:
  - `win-x64` (PE64 console & GUI, MS x64 ABI, NASM & `--asm=ml64`).
  - `linux-x64` (ELF64 statis zero-libc, SysV AMD64 ABI, teruji di WSL Ubuntu).
  - `linux-arm64` (ELF64 statis zero-libc, AAPCS64, teruji live di `qemu-aarch64` WSL).
  - Linear scan register allocation (`--opt=1`, `rbx`/`r12`–`r15`) di `win-x64` & `linux-x64` (trafik stack `196 -> 40`).
- **Standard Library & PAL Lintas OS**: `std/mem.cz`, `std/sys.cz` (`VirtualAlloc`/`mmap`, `print`/`println`, `exit`), `std/fs.cz` (UTF-16 Win32 `*W` & Linux `openat`/`read`/`write`/`close`), `std/device.cz`, `std/ui.cz`.
- **Pengalaman Developer (DX)**: `cz init [dir]`, manifest proyek `cz.toml` (entry/target/mode/opt/out), `cz test`, `cz emit-asm`, resolusi `std/`/`pal/`/`cz_ui_win.obj` relatif terhadap `cz.exe` untuk paket portabel.
- **Self-Hosting Reproducible**: `compiler/cz_bootstrap.cz` lulus `stage1 -> stage2 -> stage3` dengan hash identik bit-for-bit (`SHA256(stage2.exe) == SHA256(stage3.exe)`).
- **Distribusi Rilis**: `scripts/package_release.ps1` membangun `dist/cz-lang-v1.0.0-win-x64.zip` + `SHA256SUMS.txt` lengkap dengan smoke test dari direktori eksternal.
