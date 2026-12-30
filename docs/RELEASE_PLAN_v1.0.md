# Cz-lang v1.0.0 — Release Readiness Plan (Archive)

This document complements the blueprint [rencana_blueprint_cz_lang.md](https://github.com/cyberzilla/cz-lang/blob/main/rencana_blueprint_cz_lang.md) with concrete exit criteria used to certify **Cz-lang v1.0.0** as ready for distribution and real-world developer use.

## Targets & Release Gate Criteria

| Slice | Deliverable | Exit Criteria | Status |
| :--- | :--- | :--- | :---: |
| **R1** | Repository audit, `.gitignore`, and Git readiness | Ignore `dist/`, `build/`, `*.elf`, `*.s`; valid Git identity | Done |
| **R2** | Cross-OS `pal/linux/` & `std/` parity | `openat`/`close`/`mmap`/`munmap` on x64 & AArch64; `std/fs.cz` & `std/sys.cz` (`sys_alloc`) working on Windows, Linux x64 (WSL), and ARM64 (`qemu-aarch64`); add `std/ui.cz` | Done |
| **R3** | `cz.toml` manifest & `cz init` | `cz init <dir>` scaffolds a ready-to-run project (`cz.toml` + `main.cz`); `cz build`/`cz run` automatically read `cz.toml` without file arguments | Done |
| **R4** | Standalone release bundle & docs | MIT `LICENSE`, `CHANGELOG.md`, `scripts/package_release.ps1` producing `dist/cz-lang-v1.0.0-win-x64.zip` + `SHA256SUMS.txt`; safe resolution of `std/`/`pal/`/`cz_ui_win.obj` from any external directory | Done |
| **R5** | Full verification & release tag | Pass `build.ps1 -Compiler zig -Test`, `build.ps1 -Compiler msvc -Test`, `tests/verify_release.ps1`, relocated zip smoke test outside repo, `git init` + commit + tag `v1.0.0` | Done |

## v1.0.0 Scope Boundaries
- **`v1.0.0` focus**: stable Windows x64 (`win-x64`) toolchain, zero-libc Linux cross-compilation (`linux-x64`, `linux-arm64`), declarative Win32 `*.czi` UI, `std/{mem,sys,fs,device,ui}.cz`, `cz.toml` manifest, reproducible 3-stage bootstrap (`stage2 == stage3`).
- **Deferred to `v1.1+`** *(subsequently delivered across `v2.0`–`v7.4`)*: native Linux `*.czi` UI (X11/Cairo), two-way Visual Form Designer, ARM64 regalloc, `enum`/`match`/`*.czi` parity, direct PE64/ELF64 emitters, and `v2.0` language features (generics, `async/await`, LSP, package manager).
