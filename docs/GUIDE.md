# Cz-lang Getting Started Guide (`v7.5.0`)

A concise guide to writing, running, debugging, and distributing **Cz-lang** applications (`*.cz` for logic, `*.czi` for declarative user interfaces).

> For detailed documentation by topic, visit the wiki index at [docs/README.md](README.md).

## 1. Installation & Building the Compiler

Cz-lang ships as a **single standalone binary (`cz.exe` / `cz`)** that embeds all **46 `std/*.cz` modules**, the `--direct` machine-code backend across 7 targets, Live Preview, Form Designer, code formatter, package manager, and LSP server — no NASM, MSVC, Zig, or LLVM is required to compile user programs.

To build the compiler from source:

```powershell
# Windows (choose either Zig or MSVC BuildTools)
.\build.ps1 -Compiler zig -Test
.\build.ps1 -Compiler msvc -Test

# Full CI gate (hygiene + Zig + MSVC + GCC -Werror + ASan/LSan/UBSan + fuzz)
.\tests\verify_ci.ps1
```

The built compiler binary is placed at `build/cz.exe`.

## 2. Your First Project (`cz init` & `cz run`)

```powershell
cz init my_app
cd my_app
cz run
```

`cz init` creates `cz.toml` and `main.cz`. Minimal program example (`main.cz`):

```cz
use std.sys

fn main() -> u32 {
    sys.println("Hello from Cz-lang!")
    return 0
}
```

For the smallest possible CLI binary (`<= 2,048 B` on Windows), pass `--no-rsrc`:

```powershell
cz build examples/hello.cz --no-rsrc --out=build/hello.exe
```

## 3. Language Essentials (`*.cz`)

- **Variables & constants**: `let` (immutable), `var` (mutable), `const` (compile-time), `state` (global / UI-reactive).
- **Primitive & composite types**: `i8 i16 i32 i64 isize u8 u16 u32 u64 usize f32 f64 bool str ptr void *T [N]T []T ?T Result<T, E> Option<T>`.
- **Data structures**: `struct`, `packed struct`, `enum`, and `match` (exhaustiveness-checked by `sema`).
- **Deterministic cleanup**: `defer` runs in **LIFO** order upon leaving scope, `return`, `break`, or `continue`.
- **No GC**: manage memory with stack arrays, `std.arena`, `sys_alloc` / `sys_free_sized`, and `defer`.
- **Advanced features**: generics `<T>`, `trait` / `impl`, `async` / `await` syntax, named arguments, and conditional compilation `#if target.os == "windows"` / `"linux"`.

```cz
use std.sys
use std.result
use std.vec
use std.map

fn main() -> i32 {
    defer sys.println("LIFO cleanup")

    var buf: [4]i64 = [0; 4]
    var v = vec_i64_init(&buf[0], 4)
    vec_i64_push(&v, 42)

    var slots: [8]MapStrEntry = [MapStrEntry { hash: 0, key: "", val: 0, tag: 0 }; 8]
    var m = map_str_init(&slots[0], 8)
    map_str_set(&m, "answer", vec_i64_get_or(&v, 0, 0))

    let r = res_ok_i64(map_str_get_or(&m, "answer", -1))
    sys.println("value={res_unwrap_or_i64(r, 0)}")
    return 0
}
```

See [LANGUAGE.md](LANGUAGE.md) for the full reference.

## 4. Your First GUI App (`*.czi` + `*.cz`)

`*.czi` files describe the UI declaratively using 13 built-in widgets (`window`, `column`, `row`, `label`, `button`, `input`, `textarea`, `checkbox`, `progress`, `slider`, `tab`, `list`, `table`).

```czi
// app.czi
window ToolWin(title: "Quick Note", width: 420, height: 260, style: "fixed_dialog", maximize: false) {
    column(padding: 14, gap: 8) {
        label(id: lblInfo, text: "Ready", size: 16, bold: true)
        input(id: txtNote, text: "", placeholder: "Type something...")
        button(id: btnApply, text: "Apply")
    }
}
```

```cz
// app.cz (do NOT define fn main() in GUI files — emits warn[CZ105])
use ui "app.czi"

on ToolWin.btnApply.click {
    ToolWin.lblInfo.text = ToolWin.txtNote.text
}
```

```powershell
# Run instantly without compiling to .exe (auto hot-reload / F5)
cz preview app.cz

# Edit visually two-way (drag reorder, inspector, Undo, Ctrl+S -> *.czi)
cz design app.czi

# Compile standalone with automatic title bar icon & manifest
cz build app.cz --out=build/app.exe
cz build app.cz --target=linux-x64 --ui=cairo --out=build/app.elf
```

> **Important tip:** In a `*.cz` file that imports a UI with `use ui "..."`, **do not** define `fn main()`. In `--direct` mode, a user-defined `main()` bypasses `cz_ui_run()` and prevents the window from appearing (the compiler emits `warn[CZ105]`).

See [UI_AND_CZI.md](UI_AND_CZI.md) for details.

## 5. Daily Workflow & Tooling

| Task | Command |
| :--- | :--- |
| Format source files | `cz fmt src/ --check` or `cz fmt app.cz` |
| Add local / git dependency | `cz pkg add mylib path/to/lib` or `cz pkg add mylib --git=<url> [--ref=<ref>]` |
| Fetch from HTTP/HTTPS registry | `cz pkg fetch greet --registry=https://host/reg` |
| Lock & verify SHA-256 hashes | `cz pkg lock` then `cz pkg verify` |
| Windows debug build (PDB v7.0) | `cz build app.cz -g --out=build/app.exe` |
| Custom exe icon & metadata | `cz build app.cz --app-name="Demo" --app-version=1.2.0.0 --company="Acme" --icon=app.ico` |
| Run golden test suite | `cz test tests/golden` |
| VS Code extension + LSP | Install from [`editors/vscode/`](https://github.com/cyberzilla/cz-lang/tree/main/editors/vscode) |

See also: [CLI_AND_TOOLING.md](CLI_AND_TOOLING.md), [STDLIB.md](STDLIB.md), and [ARCHITECTURE_AND_FFI.md](ARCHITECTURE_AND_FFI.md).

## 6. Reference Apps to Explore

- **Everyday desktop utilities**: `examples/notes_app/` (`std.result`, `std.vec`, `std.map`, `std.dialog`, `std.fs`) and `examples/sci_calc/` (scientific calculator + unit converter).
- **Networking & protocols**: `examples/http_client.cz`, `examples/http_server.cz`, `examples/net_diag/`.
- **Crypto, QR/Barcode & Web3**: `examples/crypto_barcode_demo.cz`, `examples/web3_demo.cz`.
- **IoT & WebAssembly**: `examples/serial_reader.cz`, `examples/serial_monitor/`, `examples/iot_gateway.cz`, `examples/wasm_contract.cz`, `examples/wasm_wasi.cz`.
