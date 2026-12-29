# Cz-lang v1.0.0 — Rencana Kesiapan Rilis (Release Plan)

Dokumen ini melengkapi blueprint `rencana_blueprint_cz_lang.md` dengan kriteria konkret agar **Cz-lang v1.0.0** siap didistribusikan dan dipakai pengembang untuk membuat aplikasi nyata.

## Target & Kriteria Lulus Rilis (Release Gate)

| Slice | Deliverable | Kriteria Lulus | Status |
| :--- | :--- | :--- | :---: |
| **R1** | Audit repositori, `.gitignore`, dan kesiapan Git | Ignore `dist/`, `build/`, `*.elf`, `*.s`; identitas Git valid | Done |
| **R2** | Paritas `pal/linux/` & `std/` lintas OS | `openat`/`close`/`mmap`/`munmap` di x64 & AArch64; `std/fs.cz` & `std/sys.cz` (`sys_alloc`) berjalan di Windows, Linux x64 (WSL), dan ARM64 (`qemu-aarch64`); tambah `std/ui.cz` | Done |
| **R3** | Manifest `cz.toml` & `cz init` | `cz init <dir>` membuat proyek siap jalan (`cz.toml` + `main.cz`); `cz build`/`cz run` otomatis membaca `cz.toml` tanpa argumen file | Done |
| **R4** | Paket rilis mandiri & dokumentasi | `LICENSE` (MIT), `CHANGELOG.md`, `scripts/package_release.ps1` menghasilkan `dist/cz-lang-v1.0.0-win-x64.zip` + `SHA256SUMS.txt`; resolusi `std/`/`pal/`/`cz_ui_win.obj` aman dari folder eksternal mana pun | Done |
| **R5** | Verifikasi penuh & tag rilis | Lulus `build.ps1 -Compiler zig -Test`, `build.ps1 -Compiler msvc -Test`, `tests/verify_release.ps1`, smoke test zip terelokasi di luar repo, `git init` + commit + tag `v1.0.0` | Done |

## Batas Ruang Lingkup v1.0.0
- Fokus rilis **v1.0.0**: toolchain stabil Windows x64 (`win-x64`), cross-compile Linux zero-libc (`linux-x64`, `linux-arm64`), UI deklaratif Win32 `*.czi`, `std/{mem,sys,fs,device,ui}.cz`, manifest `cz.toml`, bootstrap 3-tahap reproducible (`stage2 == stage3`).
- Dijadwalkan ke **v1.1+**: UI `*.czi` native Linux (X11/Wayland), Visual Form Designer dua arah, regalloc ARM64, paritas penuh `cz_bootstrap.cz` untuk `enum`/`match`/`*.czi`, *direct PE64/ELF64 emitter*, serta fitur bahasa v2.0 (*generics*, `async/await`, LSP, package manager).
