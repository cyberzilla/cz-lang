# CLI, Testing, Packaging & Diagnostics Reference (`cz v8.5.0`)

Verified directly against `.\build\cz.exe --help` (`v8.5.0`) and `docs/CLI_AND_TOOLING.md`.

---

## 1. Exact `cz.exe` Subcommands

> **Important:** There is **no** `cz check` subcommand (it fails with `error[CZ072]`). To verify compilation, use `cz build`, `cz run`, `cz preview --headless-test`, `cz design --headless-test`, or `cz lsp --self-test`.

```text
cz init [dir]
cz preview [file.czi|file.cz|cz.toml] [--headless-test]
cz design [file.czi|file.cz|cz.toml] [--headless-test]
cz fmt [file.cz|file.czi|dir] [--check]
cz lsp [--self-test]
cz pkg <list|add <name> <path>|add <name> --git=<url> [--ref=<ref>]|fetch <name> --registry=<url_or_dir> [--version=<semver>]|publish <name> <ver> <file.cz> --registry=<dir>|lock|verify> [--manifest=cz.toml]
cz build [file.cz|file.czi|cz.toml] [options]
cz run [file.cz|file.czi|cz.toml] [build options]
cz emit-asm [file.cz|file.czi|cz.toml] [--target=win-x64|win-x86|linux-x64|linux-x86|linux-arm64] [--asm=auto|nasm|ml64] [--opt=0|1] [--out=<path>]
cz test [dir] [--opt=0|1] [--filter=<substr>] [--junit=<out.xml>] [--json=<out.json>]
cz bench <file.cz> [--iters=N] [--warmup=W] [--opt=0|1|2|3] [--target=<t>]
cz doc [file.cz|dir] [-o <out.md>|--out=<out.md>]
cz bindgen-c <header.h> [--lib=<name>] [-o <out.cz>|--out=<out.cz>]
cz emit-android-host -o <dir>
cz --help | --version
```

## 2. Build & Run Flags

| Flag | Default | Description |
| :--- | :--- | :--- |
| `--target=<t>` | `win-x64` | `win-x64`, `win-x86`, `win-arm64`, `linux-x64`, `linux-x86`, `linux-arm64`, `android-arm64`, `android-x64`, `macos-x64`, `macos-arm64`, `wasm32` |
| `--direct` / `--asm=direct` | enabled | Zero-tool direct binary emitter |
| `--asm=auto\|nasm\|ml64` | `direct` | External assembler backend |
| `--mode=cli\|gui\|dll\|so\|dylib\|shared` | auto | Auto-selects `gui` when `use ui` is present |
| `--exports=<fn1,fn2>` | — | Exported symbols for shared libraries (`.dll`/`.so`/`.dylib`) |
| `--ui=wire\|cairo\|auto` | `wire` | Linux GUI renderer |
| `--opt=0\|1\|2\|3\|s\|z` | `1` | Enables folding, copy-prop, CSE, LICM, leaf inline, TCO, Mem2Reg, tree-shaking, linear-scan regalloc |
| `--safe` | off | Deterministic hardware bounds-check traps (`IR_TRAP`) |
| `--borrow-check` | off | Static escape (`CZ037`), double-free (`CZ038`), use-after-free (`CZ039`) |
| `--aslr` | off | ASLR relocations for `win-x86` |
| `-g` / `--debug` | off | CodeView `RSDS` + PDB v7.0 on `win-x64` |
| `--strip` | off | Strip debug/symbol overhead |
| `--bindgen` | off | `wasm32` ES module `<out>.js` + `<out>.d.ts` bindings |
| `--no-rsrc` | off | Skip `.rsrc` (Windows) / `.desktop`+`.svg` (Linux); minimal CLI binary size |
| `--app-name=<name>` | title/`cz.toml` | Version info / manifest / `.desktop` name |
| `--app-version=<x.y.z.w>` | default | `VS_FIXEDFILEINFO` version string |
| `--company=<name>` | `Cz-lang` | `CompanyName` in `VS_VERSIONINFO` |
| `--icon=<file.ico>` | `"CZ"` badge | Custom Windows `.ico` (`CZ076` if missing/corrupt) |
| `-o <path>` / `--out=<path>` | derived | Output path |

## 3. Project Manifest (`cz.toml`)

Loaded automatically by `build`, `run`, `preview`, and `design` (CLI flags override `cz.toml`):

```toml
entry = "main.cz"
target = "win-x64"
mode = "gui"
opt = 1
out = "dist/my_app.exe"

name = "My App"
version = "1.0.0.0"
company = "Cyberzilla"
icon = "assets/app.ico"
rsrc = true

[dependencies]
utils = "./vendor/utils"
```

## 4. Target Matrix (`11` Targets)

| Target | Format | Notes |
| :--- | :--- | :--- |
| `win-x64` | PE64 (`0x8664`) | Full GDI+ GUI, `.rsrc`, `RSDS` + PDB v7.0, `.dll` |
| `win-x86` | PE32 (`0x014C`) | Full GDI+ GUI, `--aslr` opt-in, `.dll` |
| `win-arm64` | PE64 (`0xAA64`) | CLI & `.dll`; GUI not yet (`CZ055`) |
| `linux-x64` | ELF64 (`EM_X86_64`) | Wire/Cairo/Auto GUI, DWARF v4 `.debug_line`, `.so` |
| `linux-x86` | ELF32 (`EM_386`) | Wire/Cairo/Auto GUI, `.so` |
| `linux-arm64` | ELF64 (`EM_AARCH64`) | Wire/Cairo/Auto GUI, `.so` |
| `android-arm64` | ELF64 (`EM_AARCH64`, 16 KB align) | Bionic `.so` + zero-NDK APK (`CzHost`), live-verified on device |
| `android-x64` | ELF64 (`EM_X86_64`, 16 KB align) | Bionic `.so` + zero-NDK APK (emulator untested) |
| `macos-x64` | Mach-O 64 (`0x01000007`) | Experimental CLI/dylib + ad-hoc SHA-256 `LC_CODE_SIGNATURE` |
| `macos-arm64` | Mach-O 64 (`0x0100000C`) | Experimental Apple Silicon CLI/dylib (16 KB pages) |
| `wasm32` | WebAssembly | `--bindgen` emits zero-dep `.js` + `.d.ts` + `.czi` HTML/JS |

## 5. Compiler Build & Verification Suites

```powershell
# 1. Regenerate embedded assets (only when modified)
.\scripts\gen_embedded_std.ps1
.\scripts\gen_embedded_android_host.ps1

# 2. Rebuild cz.exe (-Wall -Wextra -Wpedantic -Werror)
.\build.ps1

# 3. Run unit & phase verification suites
.\build\test_phase1_s1.exe
.\build\test_phase1_s2.exe
.\tests\verify_phase1.ps1
.\tests\verify_shared.ps1
.\tests\verify_arm64.ps1
.\tests\verify_phase2_1.ps1
.\tests\verify_phase2_2.ps1
.\tests\verify_phase3.ps1
.\tests\verify_phase4.ps1
.\tests\verify_phase5.ps1
.\tests\verify_phase6.ps1

# 4. Self-hosting 3-stage bootstrap check
.\tests\verify_bootstrap.ps1

# 5. Standalone test files named _test_*.cz (run directly; cz test skips leading underscore)
.\build\cz.exe run examples\cz_player\_test_core.cz

# 6. Headless UI & LSP checks
.\build\cz.exe lsp --self-test
.\build\cz.exe preview examples\android_adm\main.czi --headless-test
.\build\cz.exe preview examples\cz_player\main.czi --headless-test
.\build\cz.exe design examples\ui_counter\main.czi --headless-test
```

## 6. Diagnostic Codes (`CZxxx`)

| Code | Severity | Meaning |
| :--- | :--- | :--- |
| `CZ005` | error | Invalid float literal |
| `CZ010` | error | Syntax error (`*.cz` / `*.czi`) |
| `CZ012` | error | Invalid expression or non-constant `const` (e.g., `if`/`match` used as value) |
| `CZ013` | error | Imperative keyword/expression inside `*.czi` |
| `CZ014` | error | Unclosed `#if` directive (missing `#endif`) |
| `CZ020`–`CZ023` | error | Semantic errors (`CZ021` type mismatch, `CZ022` duplicate symbol) |
| `CZ024` | error | Invalid named argument |
| `CZ027` | error | Unknown type, illegal `void` field/array/slice, bad `Option`/`Result` args |
| `CZ028` | error | Int out of 64-bit range or array size outside `1..1048576` |
| `CZ029` | error | Operator incompatible with operand type |
| `CZ031` | error | Dereference non-pointer or `&` on non-lvalue |
| `CZ034` | error | Missing `fn main()` in CLI program |
| `CZ037`–`CZ039` | error | `--borrow-check`: escape/dangling (`037`), double-free (`038`), use-after-free (`039`) |
| `CZ040` | error | Module or `*.czi` file not found |
| `CZ041` | error | Duplicate widget `id:` inside a `window`/`component` |
| `CZ050` | error | Unsupported target or `emit-asm` feature |
| `CZ055` | error | Backend limitation (e.g., GUI on `win-arm64`) |
| `CZ070` | error | Input I/O, manifest, or `cz pkg` failure |
| `CZ072` | error | Unknown CLI subcommand/flag (e.g., `cz check`) |
| `CZ073`–`CZ075` | error | External assembler/linker missing or failed |
| `CZ076` | error | Output write failure or corrupt `--icon=` `.ico` |
| `CZ100` | warn | Unused local variable (`let _x` to silence) |
| `CZ101` | warn | Unreachable code |
| `CZ103` | warn | Variable shadows outer scope |
| `CZ104` | warn | Interactive `.czi` control lacks `on` handler (suppressed when `eid:` is set) |
| `CZ105` | warn | GUI file (`use ui`) defines `fn main()` — bypasses `cz_ui_run()` in `--direct` mode |
