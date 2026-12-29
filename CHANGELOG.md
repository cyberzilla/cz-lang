# Changelog — Cz-lang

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
