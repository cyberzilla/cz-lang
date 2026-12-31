# CLI, `cz.toml`, Package Manager, Debugging & Diagnostics Reference

All subcommands run through the single standalone compiler binary **`cz`** (`cz.exe` on Windows).

---

## 1. CLI Subcommands

```text
cz init [dir]
cz build [file.cz|file.czi|cz.toml] [build options]
cz run [file.cz|file.czi|cz.toml] [build options]
cz preview [file.czi|file.cz|cz.toml] [--headless-test]
cz design [file.czi|file.cz|cz.toml] [--headless-test]
cz emit-asm [file.cz|file.czi|cz.toml] [--target=...] [--asm=auto|nasm|ml64] [--opt=0|1] [--out=<path>]
cz fmt [file.cz|file.czi|dir] [--check]
cz lsp [--self-test]
cz pkg <list|add <name> (<path>|--git=<url> [--ref=<ref>])|fetch <name> --registry=<url_or_dir>|lock|verify> [--manifest=cz.toml]
cz test [dir] [--opt=0|1] [--filter=<substr>] [--junit=<out.xml>] [--json=<out.json>]
cz bench <file.cz> [--iters=N] [--warmup=W] [--opt=0|1|2|3] [--target=<t>]
cz doc [file.cz|dir] [-o <out.md>|--out=<out.md>]
cz bindgen-c <header.h> [--lib=<name>] [-o <out.cz>|--out=<out.cz>]
cz --help | -h | help
cz --version | -v
```

## 2. Build & Run Flags

| Flag | Default | Description |
| :--- | :--- | :--- |
| `--target=<t>` | `win-x64` | Target: `win-x64`, `win-x86`, `win-arm64`, `linux-x64`, `linux-x86`, `linux-arm64`, `android-arm64`, `android-x64`, `macos-x64`, `macos-arm64` *(experimental CLI)*, `wasm32`. |
| `--direct` / `--asm=direct` | enabled | Emit native binaries directly from IR without an external assembler or linker. |
| `--asm=auto\|nasm\|ml64` | `direct` | Select an external assembly backend (Windows/Linux x64/arm64 only). |
| `--mode=cli\|gui` | auto | Automatically `gui` when `use ui` is present, otherwise `cli`. |
| `--ui=wire\|cairo\|auto` | `wire` | Linux GUI renderer: zero-dep X11 wire protocol, anti-aliased Cairo, or auto-fallback. |
| `--opt=0\|1\|2\|3\|s\|z` | `1` | `1` enables const-folding, copy-prop, BB-CSE, LICM, leaf inline, TCO, Mem2Reg, *tree-shaking*, and full linear-scan regalloc (`r8/r9/r11`, `xmm8–xmm15`). |
| `--safe` | off | Emit deterministic hardware bounds-check traps (`IR_TRAP`: `ud2`/`brk #1`/`unreachable`) on static array indexing (`[N]T`). |
| `--borrow-check` | off | Static escape/dangling-pointer (`CZ037`), basic-block double-free (`CZ038`), and use-after-free (`CZ039`) verification. |
| `--aslr` | off | Enable ASLR relocations on `win-x86` (`PE32`). |
| `--debug` / `-g` | off | On `win-x64`: emit CodeView `RSDS` debug directory and write a matching-GUID **PDB v7.0 (MSF 7.00)** file. |
| `--bindgen` | off | On `wasm32`: emit zero-dependency ES module `<out>.js` + TypeScript `<out>.d.ts` bindings (auto-marshal `bool`, `i64`/`u64` `bigint`, `str`, and `Uint8Array`, plus WASI/env stubs and `__cz_alloc` / `__cz_heap_reset`). |
| `--no-rsrc` | off | Skip `.rsrc` (Windows) and `.desktop`/`.svg` (Linux); restores minimal CLI size (`<= 2,048 B`). |
| `--app-name=<name>` | title/`cz.toml` | Sets `ProductName`/`FileDescription` (`VS_VERSIONINFO`), manifest, and `.desktop`. |
| `--app-version=<x.y.z.w>` | `7.5.0.0` | Sets `VS_FIXEDFILEINFO` and `FileVersion`/`ProductVersion` strings. |
| `--company=<name>` | `Cz-lang` | Sets `CompanyName` in `VS_VERSIONINFO`. |
| `--icon=<file.ico>` | `"CZ"` badge | Embeds a custom Windows `.ico` (single/multi-image, largest entry selected). Missing/corrupt files fail with `error[CZ076]`. |
| `--out=<path>` | derived | Output path for the binary / `.wasm` / `.asm` file. |
| `--headless-test` | off | For `preview` / `design`: run event and round-trip checks without opening a physical window. |

## 3. Project Configuration (`cz.toml`)

`cz build`, `cz run`, `cz preview`, and `cz design` automatically load `cz.toml` when present (CLI flags always override `cz.toml` values):

```toml
entry = "main.cz"
target = "win-x64"
mode = "gui"
opt = 1
out = "dist/my_app.exe"

# Application metadata & icon (v7.2.0+)
name = "Notes & Inventory"
version = "1.0.0.0"
company = "Acme Labs"
icon = "assets/app.ico"
rsrc = true          # set false to skip .rsrc / .desktop / .svg

[dependencies]
utils = "./vendor/utils"
```

## 4. Package Manager (`cz pkg`)

- **Local dependencies**:
  ```powershell
  cz pkg add mylib ../libs/mylib
  cz pkg list
  cz pkg lock
  cz pkg verify
  ```
- **Git dependencies** (commit SHA pinned in `cz.lock` as `|git:<url>@<sha>`):
  ```powershell
  cz pkg add mylib --git=https://github.com/user/repo.git --ref=v1.0.0
  cz pkg lock
  cz pkg verify
  ```
- **HTTP/HTTPS registry** (supports IPv4/IPv6 DNS resolution via `getaddrinfo`, *chunked* HTTP, and `https://` via `curl` without spawning a shell):
  ```powershell
  cz pkg fetch greet --registry=https://registry.example.local/cz --version=^1.2.0
  cz pkg publish greet 1.2.3 ./greet/main.cz --registry=./local_registry
  cz pkg lock
  cz pkg verify
  ```
- Additional flags: `--manifest=cz.toml`, `--lock=cz.lock`, `--cache=.cz_cache`.
- Every package is verified with pure **SHA-256 (FIPS 180-4)**; package names and relative paths are strictly checked against path traversal.

## 5. Compilation Target Matrix (`11` Targets)

| Target | Format | Entry / Zero-CRT Exit | GUI `*.czi` | Debug Info |
| :--- | :--- | :--- | :--- | :--- |
| `win-x64` | PE64 (`0x8664`) | `ExitProcess` (ASLR/NX) | GDI+ + `.rsrc` + `WM_SETICON` | `-g` → **CodeView `RSDS` + PDB v7.0** + `<out>.cz.map` |
| `win-x86` | PE32 (`0x014C`) | `ExitProcess` (`--aslr` opt-in) | GDI+ + `.rsrc` + `WM_SETICON` | `<out>.cz.map` |
| `win-arm64` | PE64 (`0xAA64`) | `ExitProcess` *(header/IAT/`.rsrc` validated)* | Not yet (`CZ055`) | — |
| `linux-x64` | ELF64 (`EM_X86_64`) | `SYS_exit(60)` | Wire X11 / Cairo / Auto + `_NET_WM_ICON` | `.symtab` + DWARF v4 `.debug_line` |
| `linux-x86` | ELF32 (`EM_386`) | `int 0x80` `SYS_exit(1)` | Wire X11 / Cairo / Auto + `_NET_WM_ICON` | `.symtab` + DWARF v4 `.debug_line` |
| `linux-arm64` | ELF64 (`EM_AARCH64`) | `SYS_exit(93)` | Wire X11 / Cairo / Auto + `_NET_WM_ICON` | `.symtab` + DWARF v4 `.debug_line` |
| `android-arm64` | ELF64 (`EM_AARCH64`, 16 KB align) | Bionic `.so` (`--mode=so`) + `scripts/build_apk.ps1` | JNI / `liblog.so` *(APK verified via `zipalign`/`apksigner`/`readelf`; untested on physical device/emulator)* | — |
| `android-x64` | ELF64 (`EM_X86_64`, 16 KB align) | Bionic `.so` (`--mode=so`) + `scripts/build_apk.ps1` | JNI / `liblog.so` *(APK verified via `zipalign`/`apksigner`/`readelf`; untested on physical device/emulator)* | — |
| `macos-x64` | Mach-O 64 (`0x01000007`) | BSD `SYS_exit(0x02000001)` *(experimental: header & SHA-256 ad-hoc `LC_CODE_SIGNATURE` validated; untested on macOS hardware)* | Not yet (`CZ055`) | Ad-hoc `CodeDirectory` v0x20400 |
| `macos-arm64` | Mach-O 64 (`0x0100000C`) | BSD `SYS_exit(1)` *(experimental Apple Silicon: 16 KB pages & SHA-256 ad-hoc `LC_CODE_SIGNATURE` validated; untested on macOS hardware)* | Not yet (`CZ055`) | Ad-hoc `CodeDirectory` v0x20400 |
| `wasm32` | WebAssembly | Exports / WASI / `--bindgen` (`.js` + `.d.ts`) | — | — |

## 6. VS Code Extension & LSP (`editors/vscode/`)

- `cz lsp` implements a **JSON-RPC stdio** server supporting **10 capabilities**: `publishDiagnostics`, `completion`, `hover`, `definition`, `references`, `workspace/symbol`, `signatureHelp`, `codeAction` (auto-import `use std.*` quick-fixes), `rename`, and `documentSymbol`.
- Quick LSP self-check: `cz lsp --self-test`.
- The VS Code extension in [`editors/vscode/`](https://github.com/cyberzilla/cz-lang/tree/main/editors/vscode) has **zero `npm` dependencies** (copy or symlink the folder into your VS Code extensions directory; set `cz.compilerPath` if `cz` is not on `PATH`).
- Editor commands: `Cz-lang: Run Current File`, `Build Current File`, `Format Current File`, `Live Preview`, `Open Form Designer`, and `Restart Language Server`.

## 7. Diagnostic Code Reference (`CZxxx`)

| Code | Severity | Meaning |
| :--- | :--- | :--- |
| `CZ005` | error | Invalid floating-point literal. |
| `CZ010` | error | Parser syntax error (`*.cz` / `*.czi`). |
| `CZ012` | error | Invalid expression or non-constant `const` initializer. |
| `CZ014` | error | Unclosed `#if` directive (missing `#endif`). |
| `CZ020`–`CZ023` | error | Semantic errors (duplicate symbol `CZ022`, type mismatch `CZ021`, etc.). |
| `CZ024` | error | Invalid named argument. |
| `CZ027` | error | Unknown type, illegal `void` in field/array/slice, or invalid generic arguments on `Option<T>`/`Result<T, E>`. |
| `CZ028` | error | Integer exceeds 64-bit range or array length outside `1..1048576`. |
| `CZ029` | error | Operator incompatible with operand type (`!`, `&&`, `||`, `~`, `[]`, float). |
| `CZ031` | error | Dereference of non-pointer or `&` applied to a non-lvalue. |
| `CZ034` | error | CLI program missing `fn main()` (or `cz preview` without `*.czi`/`use ui`/`fn main()`). |
| `CZ040` | error | Imported module or `*.czi` file not found. |
| `CZ050` | error | Unsupported target or `emit-asm` feature for the selected target. |
| `CZ055` | error | Backend limitation (e.g., GUI on `win-arm64` or invalid `wasm32` extern index). |
| `CZ070` | error | Input I/O, manifest, or `cz pkg` error (hash mismatch, path traversal, git failure). |
| `CZ072` | error | Unknown CLI subcommand/flag or missing required argument. |
| `CZ073`–`CZ075` | error | External toolchain missing or assembler/linker failed (non-`--direct` mode only). |
| `CZ076` | error | Failed writing output binary, or missing/corrupt `--icon=` `.ico` file. |
| `CZ100` | warn | Unused local variable (prefix name with `_` to silence). |
| `CZ101` | warn | Unreachable code (after `return`/`break`/`continue`). |
| `CZ103` | warn | Variable shadows an outer-scope declaration. |
| `CZ104` | warn | Interactive control (`button`, etc.) in `*.czi` has no `on` handler. |
| `CZ105` | warn | GUI file (`use ui`) defines `fn main()` — bypasses `cz_ui_run()` in `--direct` mode. |
