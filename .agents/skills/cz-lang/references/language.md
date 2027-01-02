# Cz-lang Language Reference (`*.cz`)

Grounded in `docs/LANGUAGE.md`, `std/*.cz`, and compiler `v8.5.0`.

---

## 1. File Structure & Comments

- Single-line comments: `// ...`
- Semicolons (`;`) are optional statement terminators.
- Source files must be **UTF-8**.
- CLI programs must define `fn main()` (otherwise `error[CZ034]`).
- Shared libraries (`--mode=dll|so|dylib|shared`) do **not** require `fn main()`.
- Standalone GUI apps using `use ui "main.czi"` must **not** define `fn main()` (otherwise `warn[CZ105]` bypasses `cz_ui_run()` in `--direct` mode).

## 2. Reserved Keywords (`34` + Preprocessor)

| Category | Keywords |
| :--- | :--- |
| Declarations | `fn`, `extern`, `let`, `var`, `const`, `state`, `struct`, `packed`, `enum`, `trait`, `impl` |
| Control Flow | `if`, `else`, `match`, `while`, `for`, `in`, `break`, `continue`, `return`, `defer` |
| Values & Types | `true`, `false`, `null`, `as`, `sizeof` |
| Modules & UI | `use`, `ui`, `window`, `component`, `on` |
| Advanced | `async`, `await`, `asm` |
| Preprocessor | `#if`, `#elif`, `#else`, `#endif` |

Avoid naming variables, struct fields, or local module filenames after reserved keywords (`async`, `state`, `on`, `in`, `use`, `ui`). That is why the scheduler module is `std.sched` instead of `std.async`.

## 3. Literals & String Interpolation

- Integers: `42`, `0xFF`, `0b1010` (checked against 64-bit range: `error[CZ028]`).
- Floats: `3.14`, `0.5`, `1.0e-3` (IEEE-754 `f32`/`f64`; invalid: `error[CZ005]`).
- Booleans: `true`, `false`. Null pointer: `null`.
- Strings: `"Hello\n"` supporting `\n`, `\r`, `\t`, `\\`, `\"`, `\0`.
- Zero-CRT string interpolation inside `{...}`:
  ```cz
  let name = "Alex"
  let score = 95
  sys.println("Hello {name}, score = {score}")
  ```
- Built-in `str` / slice properties: `.ptr` and `.len`.
  - When passing a string literal to a raw `ptr` or `*u8` C/JNI parameter, cast explicitly: `"foo".ptr as ptr` or `"foo".ptr as *u8`.

## 4. Type System

### Primitives

| Type | Size | Notes |
| :--- | ---: | :--- |
| `i8`, `i16`, `i32`, `i64`, `isize` | 1, 2, 4, 8, ptr | Signed integers |
| `u8`, `u16`, `u32`, `u64`, `usize` | 1, 2, 4, 8, ptr | Unsigned integers |
| `f32`, `f64` | 4, 8 | IEEE-754 floating-point |
| `bool` | 1 | `true` / `false` |
| `str` | 16 (64-bit) / 8 (32-bit) | `{ ptr, len }` UTF-8 pair (not null-terminated by type) |
| `ptr` | 8 / 4 | Untyped raw pointer (`void*`) |
| `void` | 0 | Return type only (illegal for vars/fields/arrays: `CZ021`/`CZ027`) |

### Composite & Built-in Generic Types

- **Typed pointers:** `*T` (`&lvalue` to take address, `*p` to dereference; errors: `CZ031`). Auto-deref works on `s.field` for `*Struct`.
- **Fixed-size arrays:** `[N]T` (NOT `[T; N]`; `1 <= N <= 1048576`, `CZ028`). Always require `=` initializer:
  ```cz
  var a: [4]i32 = [10, 20, 30, 40]
  var z: [8]u8 = [0; 8]
  ```
- **Slices:** `[]T` (`{ ptr, len }`).
- **Built-in Optional & Result:** `?T`, `Option<T>` (`Some(v)` / `None`), `Result<T, E>` (`Ok(v)` / `Err(e)`).
  - Do **not** declare user structs named `Result` or `Option`. Use `ResultI64`, `OptionI64`, `ResultPtr` from `std.result` when concrete structs are preferred.
- **Explicit casts:** `expr as TargetType` (no implicit lossy conversions). Chain casts when bridging signedness/pointers (e.g. `p as usize as u64`).
- **Size query:** `sizeof(T)`.

## 5. Variables, Constants & State

```cz
const MAX_RETRY: i32 = 3     // compile-time literal only (CZ012)
state counter: i64 = 0       // static global (reactive in *.czi UI)

fn example() -> i32 {
    let x: i32 = 10          // immutable
    var y = 20               // mutable, type inferred
    y += x
    return y
}
```

Shadowing emits `warn[CZ103]`. Unused locals emit `warn[CZ100]` (prefix with `_` like `let _r = ...` to silence).

## 6. Operators

- Arithmetic: `+`, `-`, `*`, `/`, `%`, unary `-`
- Bitwise (integers only, `CZ029`): `&`, `|`, `^`, `~`, `<<`, `>>`
- Comparison: `==`, `!=`, `<`, `<=`, `>`, `>=`
- Logical (`bool` only, `CZ029`): `&&`, `||`, `!`
- Compound assignment: `=`, `+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=`, `>>=`
- Memory/member: `&lvalue`, `*p`, `arr[i]`, `s.field`

## 7. Control Flow

`if` and `match` are **statements**, not value-returning expressions (`let x = if ...` triggers `CZ012`).

```cz
if n < 0 {
    return -1
} else if n == 0 {
    return 0
} else {
    return 1
}

var i: i64 = 0
while i < 10 {
    i += 1
    if i == 3 { continue }
    if i == 8 { break }
}

for j in 0..5 {
    total += j
}
```

## 8. `struct`, `packed struct`, `enum`, and `match`

```cz
struct Point { x: i64, y: i64 }

// Zero-initialized struct literal supported in stdlib/examples
var pt = Point{}

// Tightly packed layout (wire protocols, binary headers, hardware)
packed struct FrameHeader { magic: u16, kind: u8, len: u8 }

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

`sema` checks `match` exhaustiveness on enums, `Option`, and `Result`. Use `_ => { ... }` as a wildcard arm.

## 9. `defer` (LIFO Scope Cleanup)

Runs on normal block exit, `return`, `break`, and `continue` in LIFO order:

```cz
fn safe_op() -> i32 {
    defer sys.println("3. done")
    defer sys.println("2. cleanup")
    sys.println("1. start")
    return 0
}
```

## 10. Functions, Named Args, Generics, Traits, Indirect Calls & Async

```cz
// Named arguments (reorderable; invalid names trigger CZ024)
fn sub3(a: i32, b: i32, c: i32) -> i32 { return a * 100 + b * 10 + c }
let n = sub3(c: 3, a: 1, b: 2)   // 123

// Generics (monomorphized in lower_v2)
struct Box<T> { value: T }
fn pick_first<T>(a: T, b: T) -> T { return a }

// Traits & impl
struct Item { weight: i64 }
trait Scorer { fn score(self: *Item) -> i64 }
impl Scorer for Item {
    fn score(self: *Item) -> i64 { return self.weight * 2 }
}

// Function pointers & indirect dispatch (used by std.com, std.jni, std.thread)
// fn_addr(my_fn) -> ptr
// call_ptr(fp, arg1, arg2, ...) -> ptr/int (supported on x64, ARM64, x86)

// Cooperative async/await syntax (pair with std.sched event loop; no preemptive runtime yet)
async fn double_val(x: i64) -> i64 { return x + x }
```

## 11. Modules (`use`), Conditional Compilation (`#if`) & `asm`

- Embedded stdlib: `use std.sys`, `use std.net`, `use std.android_ui`
- Local files (relative): `use "./helper.cz"` or `use dl_plat`
- Declarative UI layout: `use ui "main.czi"`
- Conditional compilation works at both top-level and inside function bodies (always close with `#endif`, else `CZ014`):
  ```cz
  #if target.os == "windows"
  extern "kernel32.dll" fn Sleep(ms: u32) -> void
  #elif target.os == "android"
  extern "libc.so" fn nanosleep(req: ptr, rem: ptr) -> i32
  #elif target.os == "linux"
  extern "linux" fn cz_linux_nanosleep(req: ptr, rem: ptr) -> i32
  #endif
  ```
- Target variables: `target.os` (`"windows"`, `"linux"`, `"android"`, `"macos"`, `"wasm"`), `target.arch` (`"x64"`, `"x86"`, `"arm64"`, `"wasm32"`).
- Guard inline `asm` blocks with `#if target.arch == "..."`.

## 12. Zero-CRT Memory Discipline

1. Fixed-size stack buffers (`var buf: [256]u8 = [0; 256]`) for scratch data.
2. `std.arena` linear bump allocator over caller-owned buffers.
3. Caller-buffered `std.vec`, `std.map`, `std.strbuf`, `std.sched` (zero heap allocation).
4. `sys_alloc()` / `sys_free_sized()` (or platform `calloc`/`free`) paired with `defer`.
5. Keep C runtime helper stack buffers `<= 4 KB` per function on Windows MSVC `/Zl /GS-` to avoid unresolved `__chkstk`.
