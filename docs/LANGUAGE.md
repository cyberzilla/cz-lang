# Cz-lang Language Reference (`*.cz`)

This reference documents the complete syntax, type system, scoping rules, and modern language features of **Cz-lang** as implemented by compiler **`v7.6.0`**. For the initial formal EBNF grammar, see [SPEC_v0.1.md](SPEC_v0.1.md).

---

## 1. File Structure & Comments

- Single-line comments use `// ...` until the end of the line.
- Semicolons (`;`) are optional at the end of statements.
- Source files must be encoded in **UTF-8**.
- Every CLI program must define `fn main()` (otherwise, if no `use ui` is present, the compiler reports `error[CZ034]`).
- GUI programs import a layout with `use ui "file.czi"` and must **not** define `fn main()` (see [UI_AND_CZI.md](UI_AND_CZI.md)).

## 2. Keywords (`34` Reserved Words + Preprocessor)

The following keywords are reserved by the lexer (`src/frontend/lexer.c`):

| Category | Keywords |
| :--- | :--- |
| Declarations | `fn`, `extern`, `let`, `var`, `const`, `state`, `struct`, `packed`, `enum`, `trait`, `impl` |
| Control Flow | `if`, `else`, `match`, `while`, `for`, `in`, `break`, `continue`, `return`, `defer` |
| Values & Types | `true`, `false`, `null`, `as`, `sizeof` |
| Modules & UI | `use`, `ui`, `window`, `component`, `on` |
| Advanced | `async`, `await`, `asm` |
| Preprocessor | `#if`, `#elif`, `#else`, `#endif` |

> **Naming note:** avoid using reserved keywords such as `async`, `state`, `on`, `in`, `use`, or `ui` as module filenames (`std.sched` is used instead of `std.async`), variable names, or struct field names.

## 3. Literals & String Interpolation

- **Integers**: decimal `42`, hexadecimal `0xFF`, binary `0b1010`, with optional separators as supported by the lexer (`u64` / `i64` range check: `error[CZ028]`).
- **Floats**: `3.14`, `0.5`, `1.0e-3` (IEEE-754 `f32`/`f64`; invalid literals trigger `error[CZ005]`).
- **Booleans**: `true`, `false`.
- **Null pointer**: `null`.
- **UTF-8 strings**: `"Hello world\n"` with escapes `\n`, `\r`, `\t`, `\\`, `\"`, `\0`.
- **String interpolation**: expressions inside `{...}` are formatted automatically at runtime with zero CRT:
  ```cz
  let name = "Alex"
  let score = 95
  sys.println("Hello {name}, score = {score}")
  ```
- **Built-in `str` / slice properties**: `.ptr` (pointer to first byte) and `.len` (byte length).

## 4. Type System

### Primitive Types

| Type | Size | Description |
| :--- | ---: | :--- |
| `i8`, `i16`, `i32`, `i64`, `isize` | 1, 2, 4, 8, ptr | Signed integers. |
| `u8`, `u16`, `u32`, `u64`, `usize` | 1, 2, 4, 8, ptr | Unsigned integers. |
| `f32`, `f64` | 4, 8 | IEEE-754 floating-point numbers. |
| `bool` | 1 | Boolean (`true` / `false`). |
| `str` | 16 (64-bit) / 8 (32-bit) | Non-null-terminated UTF-8 `{ ptr, len }` pair. |
| `ptr` | 8 / 4 | Untyped raw pointer (equivalent to `void*`). |
| `void` | 0 | No return value (disallowed for variables, fields, or arrays: `CZ021`/`CZ027`). |

### Composite & Built-in Generic Types

- **Typed pointers**: `*T` (take address with `&x` on an lvalue, dereference with `*p` — `error[CZ031]`).
- **Fixed-size arrays**: `[N]T` (bounds `1 <= N <= 1048576`, `error[CZ028]`).
  - Array declarations require an `=` initializer:
    ```cz
    var a: [4]i32 = [10, 20, 30, 40]
    var z: [8]u8 = [0; 8]
    ```
  - Note the order `[N]T` (not `[T; N]`).
- **Slices**: `[]T` (pointer + length pair).
- **Compiler built-in Optional & Result**: `?T`, `Option<T>` (`Some(v)` / `None`), and `Result<T, E>` (`Ok(v)` / `Err(e)`).
  > Do not redeclare `struct Result` or `struct Option` in user code; for concrete struct-based wrappers, use `ResultI64`, `OptionI64`, and `ResultPtr` from `std.result`.
- **Explicit casts**: `expr as TargetType` (no implicit lossy conversions).
- **Type size**: `sizeof(T)`.

## 5. Variables, Constants & State

```cz
const MAX_RETRY: i32 = 3        // must be a constant literal (error[CZ012])
state counter: i64 = 0          // static global variable (reactive in *.czi UI)

fn example() -> i32 {
    let x: i32 = 10             // immutable
    var y = 20                  // mutable, inferred type
    y += x
    return y
}
```

Shadowing a variable from an outer scope is allowed but emits `warn[CZ103]`.

## 6. Operators

- **Arithmetic**: `+`, `-`, `*`, `/`, `%`, unary `-`.
- **Bitwise**: `&`, `|`, `^`, `~`, `<<`, `>>` (integers only, `error[CZ029]`).
- **Comparison**: `==`, `!=`, `<`, `<=`, `>`, `>=`.
- **Logical**: `&&`, `||`, `!` (`bool` only, `error[CZ029]`).
- **Compound assignment**: `=`, `+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=`, `>>=`.
- **Memory & member access**: `&lvalue`, `*ptr`, indexing `arr[i]`, field access `s.field` (with *auto-deref* for `*Struct`).

## 7. Control Flow

Note that in Cz-lang, `if` and `match` are **statements**, not value-returning expressions (`let x = if ...` is a syntax error `CZ012`).

```cz
fn classify(n: i32) -> i32 {
    if n < 0 {
        return -1
    } else if n == 0 {
        return 0
    } else {
        return 1
    }
}

fn loop_example() -> i64 {
    var total: i64 = 0
    var i: i64 = 0
    while i < 10 {
        i += 1
        if i == 3 { continue }
        if i == 8 { break }
        total += i
    }
    for j in 0..5 {
        total += j
    }
    return total
}
```

## 8. `struct`, `packed struct`, `enum`, and `match`

```cz
struct Point {
    x: i64,
    y: i64
}

// Tightly packed layout without padding (ideal for binary headers, wire protocols, hardware)
packed struct FrameHeader {
    magic: u16,
    kind: u8,
    len: u8
}

enum Status {
    Idle,
    Running,
    Failed(i32)
}

fn read_status(s: Status) -> i32 {
    var out: i32 = 0
    match s {
        Idle => { out = 0 }
        Running => { out = 1 }
        Failed(code) => { out = code }
    }
    return out
}
```

`sema` checks `match` exhaustiveness against all `enum` variants (including `Option`, `Result`, and user-defined enums). Use `_ => { ... }` as a wildcard arm.

## 9. `defer` (Deterministic LIFO Cleanup)

`defer` schedules a statement or block to run when exiting the current scope in **last-in, first-out (LIFO)** order — across normal block exit, `return`, `break`, and `continue`.

```cz
use std.fs
use std.sys

fn safe_write() -> i32 {
    defer sys.println("3. done")
    defer sys.println("2. cleanup")
    sys.println("1. start")
    return 0
}
```

## 10. Functions, Named Arguments, Generics, Traits & Async

```cz
// Named arguments (may be reordered or mixed with positional args; invalid triggers error[CZ024])
fn sub3(a: i32, b: i32, c: i32) -> i32 {
    return a * 100 + b * 10 + c
}
let n = sub3(c: 3, a: 1, b: 2)   // 123

// Generic structs & functions (monomorphized in lower_v2)
struct Box<T> { value: T }
fn pick_first<T>(a: T, b: T) -> T { return a }

// Traits & implementations
struct Item { weight: i64 }
trait Scorer {
    fn score(self: *Item) -> i64
}
impl Scorer for Item {
    fn score(self: *Item) -> i64 { return self.weight * 2 }
}

// async / await syntax (deterministic lowering; use std.sched for cooperative event loops)
async fn double_val(x: i64) -> i64 { return x + x }
```

## 11. Module System (`use`) & Conditional Compilation (`#if`)

- Embedded standard library modules: `use std.sys`, `use std.net`, `use std.vec`, etc.
- Local modules relative to the importing file: `use "./helper.cz"` or `use "sci_math.cz"`.
- Declarative UI layouts: `use ui "main.czi"`.
- Missing modules trigger `error[CZ040]` or `error[CZ070]`.
- Cross-OS and cross-architecture conditional compilation (every `#if` must be closed with `#endif`, otherwise `error[CZ014]`):

```cz
#if target.os == "windows"
extern "kernel32.dll" fn Sleep(ms: u32) -> void
#elif target.os == "linux"
extern "linux" fn cz_linux_nanosleep(req: ptr, rem: ptr) -> i32
#endif
```

Supported target variables include `target.os` (`"windows"`, `"linux"`, `"wasm"`) and `target.arch` (`"x64"`, `"x86"`, `"arm64"`, `"wasm32"`).
