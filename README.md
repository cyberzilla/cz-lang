# Cz-lang v1.0.0

**Cz-lang** adalah bahasa pemrograman sistem native *zero-CRT* dengan disiplin dua ekstensi file:
- `*.cz` — logika, modul, struct/packed struct, enum/match, akses hardware/FFI, dan event handler.
- `*.czi` (*Cz Interface*) — tata letak UI deklaratif murni (*design-first*, bebas logika imperatif, dapat dijalankan sendiri tanpa kode aksi).

Seluruh compiler bootstrap (`build/cz.exe`) ditulis dalam **C11 murni tanpa dependensi eksternal**, dan compiler mandiri (`compiler/cz_bootstrap.cz`) telah lulus **3-stage reproducible bootstrap** (`SHA256(stage2) == SHA256(stage3)`).

## Persyaratan Toolchain
- **Compiler host C11** (salah satu): [Zig](https://ziglang.org/) atau MSVC BuildTools (`cl.exe` / `ml64.exe` / `link.exe` + Windows SDK).
- **Target Windows x64 (`win-x64`)**: NASM (default sesuai spesifikasi) atau `--asm=ml64` (MSVC lokal).
- **Target Linux (`linux-x64`, `linux-arm64`)**: `zig cc` untuk cross-compile ELF64 statis tanpa libc (plus WSL + `qemu-aarch64` untuk eksekusi uji live).

## Build & Verifikasi Penuh
```powershell
# Build compiler dan jalankan seluruh suite (Fase 1-6, bootstrap 3-stage, ARM64, golden)
.\build.ps1 -Compiler zig -Test
.\build.ps1 -Compiler msvc -Test
```

## Pemakaian CLI (`cz.exe`)
```powershell
# Buat proyek baru (cz.toml + main.cz) dan langsung jalankan
.\build\cz.exe init my_app
cd my_app
..\build\cz.exe run

# CLI Windows x64 zero-CRT (~2 KB untuk hello.cz)
.\build\cz.exe run examples/hello.cz

# Live UI Preview & Eksekusi CLI tanpa compile ke .exe (Dynamic Win32 FFI + auto hot-reload / F5!)
.\build\cz.exe preview examples/ui_counter/main.czi
.\build\cz.exe preview examples/ui_counter/main.cz
.\build\cz.exe preview examples/ui_form/main.cz
.\build\cz.exe preview examples/hello.cz

# Layout UI deklaratif murni (*.czi berdiri sendiri)
.\build\cz.exe build examples/ui_counter/main.czi --out=build/counter.exe

# UI terikat event handler (*.cz + *.czi)
.\build\cz.exe build examples/ui_counter/main.cz --out=build/counter_app.exe

# Cross-compile ELF64 zero-libc dari Windows (gunakan proyek `use std.sys`, mis. hasil `cz init`)
.\build\cz.exe build my_app\main.cz --target=linux-x64 --out=build/my_app.elf
.\build\cz.exe build my_app\main.cz --target=linux-arm64 --out=build/my_app_arm64.elf

# Paket rilis portabel (dist/cz-lang-v1.0.0-win-x64.zip + SHA256SUMS.txt + smoke test)
.\scripts\package_release.ps1

# Golden test suite
.\build\cz.exe test tests/golden
```

Opsi utama: `--target=win-x64|linux-x64|linux-arm64`, `--asm=auto|nasm|ml64`, `--mode=cli|gui`, `--opt=0|1`, `--out=<path>`.

## Struktur Direktori
- `docs/SPEC_v0.1.md` — spesifikasi formal grammar EBNF, keyword, presedensi operator, kode diagnostik `CZxxx`, dan ADR.
- `src/` — compiler bootstrap C11 (`common/`, `frontend/`, `ir/`, `backend/`, `driver/`).
  - Backend terisolasi penuh di `src/backend/`: `regalloc.c`, `emit_x64_win.c`, `emit_x64_linux.c`, `emit_arm64.c`.
- `compiler/` — implementasi compiler self-hosted dalam Cz-lang (`cz_tokens.cz`, `cz_ast.cz`, `cz_parser.cz`, `cz_czi_parser.cz`, `cz_sema.cz`, `cz_ir.cz`, `cz_emit_x64.cz`, `czc_v1.cz`, `cz_bootstrap.cz`).
- `pal/` — Platform Abstraction Layer (`pal/win/cz_ui_win.c`, `pal/linux/cz_sys_linux.S`, `pal/linux/cz_sys_arm64.S`).
- `std/` — standard library dalam Cz-lang (`mem.cz`, `sys.cz`, `fs.cz`, `device.cz`, `ui.cz`).
- `scripts/` — otomasi packaging rilis (`package_release.ps1`).
- `examples/` — contoh referensi (`hello.cz`, `serial_reader.cz`, `ui_counter/`).
- `tests/` — unit test C, skrip E2E per fase, bootstrap 3-stage, ARM64, rilis, dan `tests/golden/`.
- `docs/RELEASE_PLAN_v1.0.md` — checklist kesiapan rilis v1.0.0.
- `rencana_blueprint_cz_lang.md` — blueprint arsitektur dan checklist fase proyek.

## Catatan Arsitektur
- **Zero-CRT**: entry point Windows x64 memanggil `ExitProcess`; Linux x64 memakai `SYS_exit(60)`; Linux AArch64 memakai `SYS_exit(93)`.
- **Regalloc (`--opt=1`)**: linear scan Poletto–Sarkar atas 5 register callee-saved (`rbx, r12–r15`) pada `win-x64` dan `linux-x64` (~79,6% pengurangan trafik stack `[rbp - N]`).
- **UTF-8 internal**: konversi UTF-16 hanya dilakukan di batas Win32 API `*W` (`pal/win/` dan `std/fs.cz`).
- **Reproducible self-hosting**: jalankan `.\tests\verify_bootstrap.ps1` untuk membuktikan `SHA256(stage2.exe) == SHA256(stage3.exe)`.
