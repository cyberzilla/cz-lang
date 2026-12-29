# Changelog — Cz-lang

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
