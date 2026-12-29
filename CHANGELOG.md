# Changelog — Cz-lang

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
