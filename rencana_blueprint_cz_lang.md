# Cz-lang Development Plan & Blueprint (v0.1 – v1.0)

- **Status:** Planning / Phase 0 (Specification)
- **Official Name & Repo:** **Cz-lang** (short brand: **Cz**, repository: `cz-lang`)
- **File Extensions (2-Extension Discipline):**
  - `*.cz` — Logic, modules, CLI utilities, and *event handlers* (no duplicate `.h` headers)
  - `*.czi` — **Cz Interface**: pure visual interface (*UI layout*) declarations, free of imperative logic
- **Compiler & CLI:** `cz` / `cz.exe` (single binary with `build`, `run`, `emit-asm`, and `test` subcommands)
- **Error Diagnostic Codes:** `CZxxx` (e.g., `error[CZ012]: type mismatch`, `warn[CZ104]: control has no handler`)
- **Bootstrap Host Language (v0):** Pure C11/C17 (*zero-dependency*)
- **Compilation Output:** Pure Assembly (*native binary*, without a heavy VM/CRT)
- **Primary Assembler:** NASM (Intel syntax for multi-platform); optional FASM (Windows x64 only, without a separate linker)
- **Initial Target:** Windows x86-64 (PE64 `.exe`)
- **Multi-Platform Targets:** Linux x64 (ELF64), ARM64 Linux (ELF64), Android (AArch64), macOS (Mach-O), WebAssembly (optional)

---

## 1. Vision & Design Philosophy

**Cz-lang** is an independent programming language (not merely a C *dialect*) designed to be easy to write, concise, complete in its data structures, equipped with modern *design-first* declarative UI support in the style of VB6, and capable of accessing *hardware* and OS APIs directly—producing a final *output* of a small, fast, standalone Assembly binary (*offline-first* & *zero-dependency*).

### 1.1 Language Recipe (Design DNA)

| Feature Target | Primary Reference | DNA Adopted | DNA Rejected |
| :--- | :--- | :--- | :--- |
| Easy & Concise | Kotlin, Go, Lua | *Type inference* (`let`/`var`), minimal keywords, *null-safety* (`?`), *named arguments*, string interpolation (`"Temp: {x}"`) | Layered OOP boilerplate (Java-style), rigid indentation |
| Complete & Safe | Rust (core concepts) | `enum` (*tagged union*), exhaustive `match`, `Option<T>` / `Result<T, E>` | Complex *borrow checker* & *lifetime annotations* |
| Direct to Device | Zig, C | Raw pointers (`*T`), `packed struct` (byte/bit precision), `defer`, `asm { ... }` blocks | Duplicate `.h` header files, textual *preprocessor macros* |
| Practical OS FFI | VB6 (`Declare`) | One-line `.dll` / *shared library* call declarations without C *glue code* | External COM/OCX runtimes, slow `Variant` type |
| Visual & UI | QML / SwiftUI, VB6 (`.frm`) | Pure layout files `*.czi`, *design-first* approach (optional *events*), separate `on Form.id.event` *bindings*, *reactive* `state` | Heavy *browser engines* (Electron/WebView), hundreds-of-MB GUI *frameworks* |

### 1.2 Ecosystem Conventions & Extension Discipline

Cz-lang enforces a **two-code-extension discipline** so the ecosystem stays clean for the *compiler*, *globbing*, and OS file associations:

| Component | Naming Convention | Role & Usage Examples |
| :--- | :--- | :--- |
| Official Name & Repo | **Cz-lang** (`cz-lang`) | Project title, documentation, and repository |
| Logic & Module Files | `*.cz` | Equivalent of `.bas` / `.cls` / `.frm` code (`main.cz`, `sensor.cz`, `std/ui.cz`) |
| Visual Interface Files | `*.czi` (*Cz Interface*) | Equivalent of the `.frm` design section — pure layout declarations (`main.czi`). Reusable *UserControl* elements are written as `component` blocks inside `*.czi` (no third extension created) |
| Single CLI | `cz` / `cz.exe` | `cz build main.cz --target=win-x64` or `--mode=cli\|gui` |
| Manifest File *(post v0.1)* | `cz.toml` or `cz.cfg` | Project metadata, *default* target, application icon |
| Diagnostic Codes | `CZxxx` | `error[CZ001]: unknown token`, `warn[CZ104]: control has no handler` |
| Standard Modules | `std/*.cz` | `std/mem.cz`, `std/sys.cz`, `std/fs.cz`, `std/device.cz`, `std/ui.cz` |

> **Canonical definition note for `.czi`:** In Cz-lang, the term *Interface* in **`*.czi` (*Cz Interface*)** always refers to a **visual interface (*User Interface layout*)**, not an OOP type contract. If Cz-lang ever needs type contracts/polymorphism, use the `trait` or `protocol` keyword (not `interface`) so meanings never collide.

### 1.3 Core Engineering Principles

1. **One clear way for one purpose:** Avoid duplicate features (for example, do not mix `try/catch` with `Result`).
2. **High-level syntax, thin runtime:** Visual features and `state` reactivity / control property mutations are resolved at compile time (*desugaring* / *lowering*), not through a Virtual DOM or *garbage collector*.
3. **Design-first & *Visual Form Designer*-friendly:** `*.czi` files contain only visual declarations and properties so they can be round-trip *parsed* by a *Form Designer* without risking breakage to logic in `*.cz`.
4. **Zero-dependency:** The bootstrap compiler `cz.exe` and compiled binaries do not depend on heavy third-party runtimes, CDNs, or external UI libraries.
5. **Clean, readable source code:** Every compiler module, runtime component, and v0 Assembly *output* is designed to be easy for humans to inspect and *debug*.

---

## 2. Multi-Platform Compilation Architecture

The key to making **Cz-lang** multi-platform is **decoupling the frontend from the backend via a CPU- and OS-neutral Low-Level Typed IR**.

### 2.1 Compilation Pipeline (6 Stages)

```text
Source (*.cz & *.czi UTF-8)
   |
   v
[1] Lexer                   -> Token stream + metadata (file, line, column)
   |
   v
[2] Parser                  -> Logic AST (*.cz) & pure layout AST (*.czi) in Arena Allocator
   |
   v
[3] Semantic & Desugaring   -> Symbol table, type check, control ID validation, on Form.id.event binding,
                               UI/defer/interpolation lowering
   |
   v
[4] Low-Level Typed IR      -> Three-Address Code (CPU & OS agnostic)
   |
   v
[5] Light IR Optimizer      -> Constant folding, dead code elimination, static UI_MARK_DIRTY
   |
   v
[6] Pluggable Emitter       -> Target-specific Assembly (.asm)
   |
   v
Assembler / Linker          -> Native binary (.exe console/GUI, ELF, Mach-O, .so, .wasm)
```

### 2.2 Compilation Modes: CLI, GUI, & Hybrid

A single `cz.exe` *toolchain* supports three execution patterns with the flexibility of `.bas` and `.frm` in VB6—without dragging each other's overhead along:

| Project Mode | Source Pattern | Windows Subsystem / Linux Link | Behavior & Binary Overhead |
| :--- | :--- | :--- | :--- |
| **Pure CLI** *(`.bas`-style)* | Only `*.cz` with `fn main()`, no `use ui` / `*.czi` | PE64 `console` (`/SUBSYSTEM:CONSOLE`); Linux without X11/Wayland | *stdout*/*stderr* active; all `pal_ui` code and graphics *imports* are skipped completely |
| **Pure GUI** *(`.frm`-style)* | Imports `use ui "main.czi"` without `fn main()` | PE64 `GUI` (`/SUBSYSTEM:WINDOWS`); no black console window | The compiler automatically generates the *entry point* to create the main window & run the *event loop* |
| **Hybrid** *(`Sub Main` -> `Form1.Show` style)* | `fn main()` + `use ui "main.czi"` | Automatically `GUI` (can be overridden via `--mode=cli`) | Free to process CLI arguments, `--headless` mode, *single-instance* checks, then call `Main.show()` when needed |

Explicit overrides are always available via the CLI:
- `cz build main.cz --mode=cli` — forces the *console subsystem* (also useful for monitoring *debug* logs in GUI applications).
- `cz build main.cz --mode=gui` — forces the *window subsystem* without a console window.

### 2.3 Target Platform Strategy

| Target | Architecture & Format | ABI / Calling Convention | UI & Device Strategy | Priority |
| :--- | :--- | :--- | :--- | :--- |
| `win-x64` | x86-64, PE64 (`.exe`) | MS x64 (`RCX, RDX, R8, R9`, 32B shadow space, 16B align) | Win32 + Direct2D/DirectWrite (or GDI+); COM/HID/WinUSB | Phase 1 (Primary) |
| `linux-x64` | x86-64, ELF64 | SysV AMD64 (`RDI, RSI, RDX, RCX, R8, R9`, 128B red zone) | X11/Wayland + Cairo/OpenGL/Vulkan; `/dev/tty*` & syscalls | Phase 5 |
| `linux-arm64` | AArch64, ELF64 | AAPCS64 (`X0-X7`, 16B SP align) | Wayland/EGL; `/dev/tty*`, GPIO, I2C, SPI | Phase 6+ |
| `android-arm64` | AArch64, `.so` (ELF) | AAPCS64 via NDK / NativeActivity or JNI | Native surface (OpenGL ES/Vulkan) or Kotlin wrapper | Advanced optional |
| `macos-arm64` | AArch64, Mach-O | Apple ARM64 + mandatory code signing | Cocoa/AppKit + Metal; IOKit | Advanced optional |
| `wasm32` | WebAssembly (`.wat`/`.wasm`) | Stack machine + JS imports | Canvas 2D / WebGL / DOM bindings | Advanced optional |

### 2.4 Assembler & Linker Paths

| Path | Tooling | Pros | Cons | Usage |
| :--- | :--- | :--- | :--- | :--- |
| NASM + Linker *(Default)* | `nasm` + `lld-link` / `lld` | Single Intel syntax for `win64`, `elf64`, and `macho64`; easy to *debug* | Requires a separate *linking* step | Multi-platform standard |
| FASM *(Windows Option)* | Single `fasm.exe` file | Directly emits PE64 `.exe` (`console` or `GUI`) including the Import Table without a linker | Custom dialect & focused on x86/x64 | Fast Windows x64 mode |
| Direct PE64 Emitter | No external tools | 100% *standalone* inside a single `cz.exe` binary | Must implement x86-64 opcode encoding & PE headers directly | Advanced post-v1.0 stage |

---

## 3. Language Design & Type System

### 3.1 Primitive Data Types (Explicit Cross-OS Sizes)

Avoid ambiguous types like `int` or `long` because their sizes differ between Windows (LLP64) and Linux (LP64).

- **Signed integers:** `i8`, `i16`, `i32`, `i64`, `isize`
- **Unsigned integers:** `u8`, `u16`, `u32`, `u64`, `usize`
- **Floating-point:** `f32`, `f64`
- **Boolean & Text:** `bool`, `str` (UTF-8 slice `{ ptr: *u8, len: usize }`)
- **Memory & Collections:** `ptr` (untyped pointer), `*T` (typed pointer), `[]T` (slice `{ ptr, len }`), `[N]T` (static array)
- **Empty:** `void`

### 3.2 Composite Types & Error Handling

- `struct`: Ordered layout following the target's *alignment*.
- `packed struct`: Byte/bit precision with no hidden *padding* for serial protocols, USB, binary file headers, and device registers.
- `enum`: *Tagged union* capable of carrying data per variant.
- `?T` (`Option<T>`): Explicit *null-safety*.
- `Result<T, E>`: Returns `Ok(value)` or `Err(error)` with no hidden *exceptions*.
- `match`: *Exhaustive* pattern matching validated at compile time.

### 3.3 Memory Model (No Garbage Collector)

1. **Stack frame:** Default local variables with fixed size.
2. **Scoped Arena:** Fast allocation (*bump pointer*) for temporary strings, parsing, and a single UI layout frame; the entire arena resets at once when the *scope* ends.
3. **Explicit heap:** Via the standard allocator (`pal_sys`) for data that outlives a function.
4. **`defer`:** Guarantees cleanup code (such as `CloseHandle` / closing a *socket*) runs right before the function returns on every exit path.

### 3.4 FFI, Devices & Conditional Compilation

- VB6-style one-line external library declaration: `extern "kernel32.dll" fn ReadFile(...) -> bool`
- Inline assembly block for hardware-level operations: `asm { ... }`
- Static compile-time target selection: `#if target.os == "windows" ... #elif target.os == "linux" ... #endif`

### 3.5 Declarative Visual Layer Design (`*.czi`, Design-First ala VB6)

- **Separation of layout & logic:** `*.czi` files contain only `window`, `component`, container (`column`, `row`), and control (`label`, `button`, etc.) declarations together with their visual properties.
- **Optional events (*no-op* by default):** Controls in `*.czi` can be compiled and run without a single line of action code—*hover*/press effects still work in `pal_ui`, and the *compiler* does not emit empty handler *stubs* in Assembly (optionally emitting `warn[CZ104]` in release mode).
- **Separate bindings in `*.cz`:** Connect logic from `*.cz` files using `use ui "main.czi"` and `on Window.id.event { ... }` blocks.
- **Direct mutation & static reactivity:** Both direct control property mutation (`Main.lblStatus.text = "Ready"`) and `state` variables are *lowered* to the same IR mechanism (`UI_MARK_DIRTY`), so `pal_ui` only redraws changed regions without a *Virtual DOM*.
- **Ready for a two-way *Visual Form Designer*:** Because they are free of imperative logic, `*.czi` files can be rewritten by a *Form Designer* (drag-and-drop) without touching or breaking `*.cz` files.

### 3.6 Initial v0.1 Keyword List

```text
fn, extern, return, let, var, const, struct, packed, enum,
if, else, match, while, for, in, break, continue, defer,
true, false, null, as, sizeof, asm,
use, ui, window, component, state, on
```

### 3.7 File Separation Example (`main.czi` + `main.cz`)

**File `main.czi` (Pure layout — valid to run even with no actions in `main.cz`):**

```text
window Main(title: "Monitor Sensor", width: 420, height: 240, theme: dark) {
    column(padding: 20, gap: 12) {
        label(id: lblSuhu, text: "Suhu: -- C", size: 24, weight: bold)
        label(id: lblStatus, text: "Menunggu koneksi...", color: #94a3b8)

        row(gap: 10) {
            button(id: btnBaca, text: "Baca Device")
            button(id: btnReset, text: "Reset")
        }
    }
}
```

**File `sensor.cz` (Device module & `packed struct`):**

```text
#if target.os == "windows"
extern "kernel32.dll" fn ReadFile(
    handle: ptr,
    buffer: ptr,
    bytes_to_read: u32,
    bytes_read: *u32,
    overlapped: ptr
) -> bool

extern "kernel32.dll" fn CloseHandle(handle: ptr) -> bool
#endif

packed struct SensorPacket {
    header: u8,
    status: u8,
    nilai: u16,
    checksum: u8
}

fn baca_sensor(port: ptr) -> Result<SensorPacket, str> {
    defer CloseHandle(port)

    var pkt = SensorPacket{}
    var terbaca: u32 = 0

    let ok = ReadFile(port, &pkt, sizeof(SensorPacket), &terbaca, null)
    if !ok || terbaca < sizeof(SensorPacket) {
        return Err("Gagal membaca paket dari perangkat")
    }

    return Ok(pkt)
}
```

**File `main.cz` (Separate event bindings — can be filled in incrementally):**

```text
use ui "main.czi"
use sensor

on Main.load {
    Main.lblStatus.text = "Siap"
}

on Main.btnBaca.click {
    Main.lblStatus.text = "Membaca perangkat..."
    let hasil = sensor.baca_sensor(sensor.buka_port("COM3"))
    match hasil {
        Ok(pkt) => {
            Main.lblSuhu.text = "Suhu: {pkt.nilai} C"
            Main.lblStatus.text = "Terhubung"
        }
        Err(pesan) => {
            Main.lblStatus.text = pesan
        }
    }
}

on Main.btnReset.click {
    Main.lblSuhu.text = "Suhu: -- C"
    Main.lblStatus.text = "Direset"
}
```

---

## 4. Runtime Architecture, PAL & Standard Library

### 4.1 Core Runtime (Minimal, Without a Bloated CRT)

- `arena`: *Bump allocator* for runtime/UI needs.
- `str`: UTF-8 slice operations (`len`, `slice`, `eq`, interpolation).
- `panic`: Fatal error handling and process exit codes.
- No *background garbage collector* or hidden *threads*.

### 4.2 Platform Abstraction Layer (`pal/`)

| Module | Responsibilities | Windows Implementation (`pal/win/`) | Linux Implementation (`pal/linux/`) |
| :--- | :--- | :--- | :--- |
| `pal_sys` | Memory allocation, CLI args, monotonic clock, exit | `VirtualAlloc`, `GetCommandLineW`, `QueryPerformanceCounter`, `ExitProcess` | `mmap`, `argv`/`envp`, `clock_gettime`, `syscall exit` |
| `pal_io` | Files, console, pipes, sockets | `CreateFileW`, `ReadFile`, `WriteFile`, Winsock2 | `open`, `read`, `write`, POSIX sockets |
| `pal_device` | Serial/COM, HID, USB | Win32 COM port, SetupAPI/WinUSB/HID | `/dev/tty*`, `termios`, `ioctl`, `libusb`/hidraw |
| `pal_ui` | Window, event loop, input, 2D canvas | Win32 + Direct2D/DirectWrite (or GDI+) | X11/Wayland + Cairo/OpenGL/Vulkan |

### 4.3 Standard Library (`std/*.cz`)

Written as much as possible in **Cz-lang** itself on top of the `pal/` contract:
- `std/mem.cz`: *Arena* utilities, byte buffer copy/set.
- `std/sys.cz`: Process arguments, environment, time, exit.
- `std/fs.cz`: File & directory read/write.
- `std/device.cz`: Serial framing, `packed struct` reading, *endianness helpers*.
- `std/ui.cz`: *Widget* definitions, *layout box model* (flex/column/row), dark theme, and *event dispatch*.

---

## 5. Critical ABI Rules & Platform Conventions

### 5.1 Windows x64 (MS x64 ABI)
- First 4 integer/pointer arguments: `RCX`, `RDX`, `R8`, `R9` (5th argument onward on the stack).
- Must reserve **32 bytes of shadow space** before the `call` instruction.
- The `RSP` register must be **16-byte** aligned immediately before `call`.
- Return value is placed in `RAX`.
- Without a CRT, the *entry point* must end with a call to `ExitProcess`, **not** a `ret` instruction.

### 5.2 Linux x64 (SysV AMD64 ABI)
- First 6 integer/pointer arguments: `RDI`, `RSI`, `RDX`, `RCX`, `R8`, `R9`.
- Provides a 128-byte *red zone* below `RSP`.
- `RSP` must remain 16-byte aligned before `call`.

### 5.3 ARM64 (AAPCS64)
- First 8 arguments: `X0` through `X7`.
- Stack pointer `SP` must always remain 16-byte aligned.

### 5.4 Cross-OS String Rules
- All internal text inside the `cz` compiler, IR, and `std/*.cz` must be **UTF-8**.
- UTF-8 to UTF-16 (*wide char*) conversion may only happen inside `pal/win/` right when calling Win32 functions ending in `W`.

---

## 6. Initial Low-Level Typed IR Specification (Three-Address Code)

IR instructions are intentionally uniform and free of physical register names:

- **Allocation & Memory:** `ALLOC_STACK`, `LOAD`, `STORE`, `FIELD_PTR`, `INDEX_PTR`, `CAST`, `SIZEOF`
- **Constants & Arithmetic:** `CONST_INT`, `CONST_FLOAT`, `CONST_STR`, `ADD`, `SUB`, `MUL`, `DIV`, `MOD`, `NEG`
- **Bitwise & Comparisons:** `AND`, `OR`, `XOR`, `SHL`, `SHR`, `CMP_EQ`, `CMP_NE`, `CMP_LT`, `CMP_LE`, `CMP_GT`, `CMP_GE`
- **Control Flow:** `LABEL`, `JMP`, `JMP_IF`, `JMP_UNLESS`, `RET`
- **Calls:** `CALL`, `EXTERN_CALL` (stores symbol & library name for the Import Table)
- **UI Metadata (Pre-Lowering):** `UI_MARK_DIRTY(widget_or_state_id)` inserted automatically after mutating a control property or bound `state`.

In v0.1, the emitter simply maps each virtual IR value to a stack slot `[rbp - offset]` and evaluates it through the `RAX` accumulator. Register allocation optimization (*linear scan register allocation*) is deferred until Phase 6.

---

## 7. Project Directory Structure (`cz-lang/`, C11/C17 Bootstrap)

```text
cz-lang/
  rencana_blueprint_cz_lang.md
  docs/
    SPEC_v0.1.md            # Formal Phase 0 specification (keywords, precedence, EBNF, CZxxx, ADRs)
  src/
    main.c                  # cz.exe CLI: build, run, emit-asm, test, --target, --mode, --out, --opt
    common/
      arena.c / arena.h     # Bump allocator (AST, IR, string interning)
      str.c / str.h         # UTF-8 slice & StringBuilder
      diag.c / diag.h       # CZxxx-formatted error reporter with line & column snippets
    frontend/
      lexer.c / lexer.h     # UTF-8 tokenizer (shared by *.cz & *.czi)
      ast.h                 # AST node definitions (*.cz logic & pure *.czi layout)
      parser.c / parser.h   # Recursive descent + Pratt expression parser
      czi_parser.c          # Dedicated parser for pure *.czi visual declarations (Designer-friendly)
      sema.c / sema.h       # Symbol table, type checker, on Form.id.event binding, & desugaring
    ir/
      ir.h                  # Three-Address Code opcode definitions
      ir_gen.c              # AST -> IR lowering + static UI dirty tracking
      ir_opt.c              # Constant folding & dead code elimination
    backend/
      backend.h             # Uniform interface contract for all emitters
      emit_x64_win.c        # x86-64 Assembly emitter (MS x64 ABI, PE64 console/GUI)
      emit_x64_linux.c      # x86-64 Assembly emitter (SysV ABI, ELF64)
      emit_arm64.c          # AArch64 emitter (later stage)
    driver/
      build.c               # Orchestrates CLI/GUI/hybrid mode detection, nasm/fasm & linker
  std/
    mem.cz
    sys.cz
    fs.cz
    device.cz
    ui.cz
  pal/
    win/                    # Win32, Direct2D/GDI+, COM port, UTF-16 conversion
    linux/                  # Syscalls, termios, X11/Wayland
  tests/
    golden/                 # Pairs of *.cz / *.czi files + expected output
  examples/
    hello.cz                # Pure CLI mode
    serial_reader.cz        # Device access / packed struct
    ui_counter/
      main.czi              # Pure layout (runnable without actions)
      main.cz               # Separate event bindings
```

---

## 8. Execution Roadmap (Phased Build Plan)

| Phase | Version | Primary Focus | Exit Criteria (Definition of Done) |
| :--- | :--- | :--- | :--- |
| Phase 0 | Spec | **Cz-lang** (`*.cz` & `*.czi`) specification and v0.1 EBNF | Final grammar document; conflict-free keyword & `CZxxx` code lists |
| Phase 1 | v0.1 | Windows x64 vertical slice `cz.exe` (pure CLI) | `*.cz` file (functions, `i64`, `bool`, `str`, `if`/`while`, `extern`) builds into a CRT-free console `.exe` |
| Phase 2 | v0.2 | Complete language core | `struct`, `packed struct`, `enum`, `match`, `Result`/`Option`, pointers/slices, `defer`, `for`, interpolation, `#if target.os` pass golden tests |
| Phase 3 | v0.3 | Device access & initial stdlib | `asm` blocks, `std/mem.cz`, `std/fs.cz`, `std/device.cz`; builds a real binary/COM port reader utility |
| Phase 4 | v0.4 | Declarative visual engine (`*.czi`, design-first) | `czi_parser.c`, optional *events* (*no-op*), `on Form.id.event` bindings, GUI & hybrid modes produce lean native `.exe` binaries |
| Phase 5 | v0.5 | First multi-platform target | `cz build --target=linux-x64` *cross-compiles* from Windows to ELF64 & runs on Linux/WSL |
| Phase 6 | v1.0 | Self-hosting & optimization | Compiler rewritten in `*.cz`; *double-bootstrap* produces bit-for-bit identical binaries + *linear scan register allocation* |

### Operational Checklists per Phase

#### Phase 0 — Core Specification
- [x] Establish the official language name (**Cz-lang**), 2-extension discipline (`*.cz` and `*.czi`), and CLI (`cz.exe`).
- [x] Establish the VB6-style *design-first* concept (optional *events*, separate bindings) and CLI/GUI/hybrid modes.
- [x] Lock the v0.1 keyword list, `CZxxx` diagnostic codes, and operator precedence table. (see `docs/SPEC_v0.1.md`)
- [x] Write a concise formal EBNF grammar for `*.cz` and `*.czi`. (see `docs/SPEC_v0.1.md`)
- [x] Freeze reference examples (`hello.cz`, `serial_reader.cz`, `ui_counter/main.czi` + `main.cz`).

#### Phase 1 — Vertical Slice (v0.1, Windows x64)
- [x] Implement `arena`, `str`, and `diag` (`error[CZxxx]` format) in pure C11/C17.
- [x] Implement UTF-8 `lexer` complete with line/column tracking.
- [x] Implement `parser` (*recursive descent* + *Pratt parser*).
- [x] Implement basic `sema` (functions, local variables, `i64`/`bool`/`str`/`ptr` types).
- [x] Implement basic `ir_gen` and `emit_x64_win.c` (MS x64 ABI, PE64 console, `ExitProcess`).
- [x] Integrate `driver/build.c` with NASM+linker (plus local `--asm=ml64` + MSVC `link.exe` option).
- [x] Verify `examples/hello.cz` calls `WriteFile` & `ExitProcess` directly.

#### Phase 2 — Complete Language Core (v0.2)
- [x] Support all explicit integer/float types and `as` *casts*.
- [x] Support `struct`, `packed struct`, `sizeof`, `*T` pointers, and `[]T` slices.
- [x] Support `enum`, `Option<T>`, `Result<T, E>`, and exhaustive `match`.
- [x] Support `defer`, `for` loops, and string interpolation.
- [x] Support `#if target.os` / `#elif` / `#endif`.
- [x] Add `ir_opt.c` (*constant folding* & *dead code elimination*).
- [x] Set up the automated `tests/golden/` suite (`cz test`).

#### Phase 3 — Devices & Initial Standard Library (v0.3)
- [x] Support `asm { ... }` blocks in parser, IR, and emitter.
- [x] Write `pal/win/` for `sys`, `io`, and `device` (UTF-16 `CreateFileW`, `VirtualAlloc`, `QueryPerformanceCounter`, `serial_reader.cz`).
- [x] Write `std/mem.cz`, `std/sys.cz`, `std/fs.cz`, and `std/device.cz`.
- [x] Build & test `examples/serial_reader.cz` or a real binary file parser.

#### Phase 4 — Native Declarative UI Engine (`*.czi`, v0.4)
- [x] Implement `frontend/czi_parser.c` (pure layout free of imperative logic, supporting `window` & `component` blocks).
- [x] Support automatic compilation modes (`CLI` / `GUI` / `hybrid`) and `--mode=cli|gui` *flags* in `driver/build.c`.
- [x] Write zero-CRT native Win32-based `pal/win/ui` (`pal/win/cz_ui_win.c`).
- [x] Implement optional *events* (*no-op* by default, *jump table* only for active *handlers*, optional `warn[CZ104]`).
- [x] Implement `on Window.id.event` *bindings*, control property mutations (`Main.lblStatus.text = ...`), and `UI_MARK_DIRTY`.
- [x] Test `examples/ui_counter/main.czi` running standalone without actions, then wired to `main.cz`.

#### Phase 5 — Multi-Platform Proof (v0.5)
- [x] Implement `backend/emit_x64_linux.c` (SysV ABI, ELF64 format, zero-CRT `SYS_exit(60)` syscall).
- [x] Implement `pal/linux/` (`cz_sys_linux.S` syscall shim, `#elif target.os == "linux"` in `std/sys.cz`).
- [x] Test *cross-compilation* from Windows using `cz build --target=linux-x64`.
- [x] Run the full CLI `tests/golden/` suite & `linux_suite.elf` on Linux / WSL Ubuntu.

#### Phase 6 — Self-Hosting & Optimization (v1.0)
- [x] Add *linear scan register allocation* in the backend stage (`src/backend/regalloc.c`, callee-saved `rbx`/`r12`–`r15` on Win64 & Linux x64, stack traffic `196 -> 40`).
- [x] Fix line-snippet *use-after-free* in `diag.c` (`line_text` copied into `DiagList.arena`) & add `p.field` *auto-deref* for `*Struct` in `sema.c` + `ir_gen.c`.
- [x] Rewrite *lexer*, *parser*, `czi_parser`, *sema*, *IR*, and *emitter* in `*.cz` *(full modular pipeline active in `compiler/`: `cz_tokens.cz`, `cz_ast.cz`, `cz_parser.cz`, `cz_czi_parser.cz`, `cz_sema.cz`, `cz_ir.cz`, `cz_emit_x64.cz`, `czc_v1.cz` -> **133,120 B** zero-CRT PE64; compiles `struct`+`*Struct`+`const`+5-arg `extern`+`str`+`fib`+loop into `v1_out.exe` **4,096 B** printing `SELF_IR_OK`, exit `42`)*.
- [x] Compile the v1 compiler using v0 -> `stage1` (`build/bootstrap/stage1.exe`, **117,248 B** from `compiler/cz_bootstrap.cz`).
- [x] Compile the v1 compiler using `stage1` -> `stage2` (`build/bootstrap/stage2.exe`, **186,880 B**, `BOOT_OK:fn=94,ir=10596,fold=13`).
- [x] Compile the v1 compiler using `stage2` -> `stage3` (`build/bootstrap/stage3.exe`, **186,880 B**).
- [x] Verify `stage2 == stage3` binary hashes (*reproducible bootstrap*, `link /BREPRO`):
  - `SHA256(stage2.asm) == SHA256(stage3.asm)` = `2795C19847778769FAD3BD0028655C79EEA6AE0DC64D60B3065B86DE2BF9FE9F`
  - `SHA256(stage2.exe) == SHA256(stage3.exe)` = `9B8FF91B7D47CB40E1923F2F1B8582A8C9A255A9B71940D35B7ECDD8DB747F85`
- [x] Start `backend/emit_arm64.c` after v1.0 stabilizes (`src/backend/emit_arm64.c`, `pal/linux/cz_sys_arm64.S`, `linux-arm64` AAPCS64 zero-libc target -> `arm64_suite.elf` **9,184 B** `EM_AARCH64`, verified **live** in WSL `qemu-aarch64`: `ARM64_OK:arch=64,sum=55,pkt=300` exit `0`, `02_const_fold` exit `42`).

---

## 9. Testing & Verification Strategy

- **Golden Tests (`tests/golden/`):** Every new feature must include at least 1 passing case (comparing *stdout* & *exit code*) and 1 compile-fail case (verifying `CZxxx` code, line, and column).
- **Subsystem Mode Validation:** Ensure CLI mode builds exclude `pal_ui` symbols/imports, while GUI mode runs without spawning a console window.
- **Standalone `*.czi` Validation:** Verify `*.czi` files without *handlers* in `*.cz` always compile cleanly and do not emit empty function *stubs* in Assembly.
- **Automated ABI Validation:** Test function calls with 1, 4, 5, and 8 parameters to verify *shadow space* and 16-byte *stack* alignment remain exact.
- **`packed struct` Validation:** Compare `sizeof` and each field *offset* against real protocol byte representations.
- **Assembly Inspection (`cz emit-asm`):** Must be available from Phase 1 so all generated code can be audited manually.

---

## 10. Discipline Rules & Risk Mitigation

1. **Lock registers & ABI inside `backend/`:** The frontend and IR must never know register names (`RCX`, `RDI`, `X0`) or *shadow space* sizes.
2. **Two-extension discipline:** Keep the ecosystem strictly to `*.cz` (logic) and `*.czi` (visual interface); do not add a third code extension.
3. **Do not build UI before FFI & `packed struct` mature:** The visual layer sits directly on top of OS API calls and accurate data structures.
4. **Control *feature creep*:** Defer full *generics*, *async/await*, *reflection*, and a *package manager* until after v1.0.
5. **Stick to one target OS through v0.4:** Avoid writing Linux or ARM64 emitters before the frontend and IR architecture are thoroughly proven on Windows x64.
6. **Maintain clean code & documentation:** Write all code in full and keep it readable, with no *minification* or confusing *macro* shortcuts.