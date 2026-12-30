# Cz-lang Formal Specification (v0.1 – Phase 0 Foundation)

- **Status:** Frozen for Phase 0 (reference for Phases 1–4 bootstrap implementation)
- **Parent Blueprint:** [rencana_blueprint_cz_lang.md](https://github.com/cyberzilla/cz-lang/blob/main/rencana_blueprint_cz_lang.md)
- **Bootstrap Host Language:** Pure C11/C17 (*zero-dependency*)
- **Source Encoding:** UTF-8 without BOM, LF or CRLF line endings

> **Phase discipline:** This document locks down the full grammar for `*.cz` and `*.czi` so the *lexer* and *parser* do not need to be rewritten between phases. The scope table in Section 1 limits which features are required in **v0.1 (Phase 1)** versus later phases.

---

## 1. Feature Scope per Phase (Anti Feature Creep)

| Feature | Phase 1 (`v0.1` CLI) | Phase 2 (`v0.2`) | Phase 3 (`v0.3`) | Phase 4 (`v0.4` UI) |
| :--- | :---: | :---: | :---: | :---: |
| `fn`, `extern`, `return`, `let`, `var`, `const` | Required | Required | Required | Required |
| `if`/`else`, `while`, `break`, `continue` | Required | Required | Required | Required |
| Types: `i64`, `i32`, `u32`, `u8`, `usize`, `bool`, `str`, `ptr`, `*T`, `void` | Required | Required | Required | Required |
| Built-in slice fields `.ptr` / `.len`, `&x`, `*p`, cast `as` | Required | Required | Required | Required |
| Arithmetic, comparison, logical, bitwise, and assignment operators | Required | Required | Required | Required |
| `i8`, `i16`, `u16`, `u64`, `isize`, `f32`, `f64`, `[N]T`, `[]T` | — | Required | Required | Required |
| `struct`, `packed struct`, `sizeof`, `enum`, `match`, `?T`, `Result<T, E>` | — | Required | Required | Required |
| `defer`, `for .. in`, string interpolation `"{expr}"`, `#if`/`#elif`/`#endif` | — | Required | Required | Required |
| `asm { ... }` blocks, `std/mem.cz`, `std/sys.cz`, `std/fs.cz`, `std/device.cz` | — | — | Required | Required |
| `*.czi`, `use ui`, `window`, `component`, `state`, `on Window.id.event`, `UI_MARK_DIRTY` | — | — | — | Required |

---

## 2. Lexical Rules (Shared by `*.cz` & `*.czi`)

### 2.1 Whitespace, Statement Terminators & Comments
- Spaces (`' '`, `'\t'`, `'\r'`) are ignored.
- **Optional semicolon (`;`):** newline (`'\n'`) acts as an *implicit terminator* **except** when the previous token is an open binary/unary operator, comma `,`, dot `.`, colon `:`, `=`, `(`, `[`, `{`, `=>`, or `->`. Implicit terminators are not inserted inside `(...)` or `[...]`.
- Line comment: `// ...` until end of line.
- Block comment: `/* ... */` (supports *nesting* so commented-out blocks stay safe).

### 2.2 Identifiers
- Pattern: `[A-Za-z_][A-Za-z0-9_]*` (ASCII identifiers for predictable ABI and linker behavior; string literals and comments remain full UTF-8).
- Case-sensitive.

### 2.3 Literals
- **Integer:** decimal (`42`, `1_000`), hexadecimal (`0xFF`, `0xFFFFFFF5`), binary (`0b1010_0101`). `_` separators allowed between digits.
  - Default inference: `i64` (signed) or adapted to explicit target type (`u32`, `u8`, etc.) with range validation in `sema` (`CZ028`).
- **Float:** `3.14`, `1.0e-5`, `0.5_0`. Default inference: `f64`.
- **String (`"..."`):** UTF-8; escapes `\n`, `\r`, `\t`, `\\`, `\"`, `\'`, `\0`, `\xHH`, `\u{HHHH}`.
  - **Interpolation (Phase 2+):** `{expr}` inside strings splits into `TOK_STR_PART` tokens and embedded expressions. Literal braces are written <code>&#123;&#123;</code> and <code>&#125;&#125;</code>.
- **Char/Byte (`'a'`):** produces a Unicode scalar (`u32`) or `u8` depending on context/ASCII.
- **Color Literal (`#RRGGBB` / `#RRGGBBAA`):** exclusive to `*.czi` lexical mode (avoids colliding with `#if` / `#elif` / `#endif` in `*.cz`).
  - In `*.cz`, `#` at line start is only valid for `#if`, `#elif`, `#else`, `#endif`.
  - In `*.czi`, `#` always starts a 6- or 8-digit hex color literal.

### 2.4 v0.1 Keyword List (Frozen — 30 Keywords)

| Category | Keywords |
| :--- | :--- |
| Declarations & Modules | `fn`, `extern`, `let`, `var`, `const`, `struct`, `packed`, `enum`, `use` |
| Control Flow | `return`, `if`, `else`, `match`, `while`, `for`, `in`, `break`, `continue`, `defer` |
| Literals & Word Operators | `true`, `false`, `null`, `as`, `sizeof`, `asm` |
| UI & Reactivity (`*.cz` / `*.czi`) | `ui`, `window`, `component`, `state`, `on` |

> *Note: later releases (`v2.0+`) added `trait`, `impl`, `async`, and `await`, bringing the current compiler lexer total to 34 keywords (see [LANGUAGE.md](LANGUAGE.md)).*

### 2.5 Reserved Identifiers (Not Hard Keywords in v0.1)
- **Primitive types:** `i8`, `i16`, `i32`, `i64`, `isize`, `u8`, `u16`, `u32`, `u64`, `usize`, `f32`, `f64`, `bool`, `str`, `ptr`, `void` (seeded in the symbol table by `sema`).
- **Built-in types & constructors (Phase 2):** `Option`, `Result`, `Some`, `None`, `Ok`, `Err`.
- **Reserved for future polymorphism:** `trait`, `protocol` (to avoid colliding with `*.czi` UI meaning).

### 2.6 Operators & Delimiters
- **1-character:** `+`, `-`, `*`, `/`, `%`, `&`, `|`, `^`, `~`, `!`, `<`, `>`, `=`, `.`, `,`, `:`, `;`, `?`, `(`, `)`, `{`, `}`, `[`, `]`, `#`
- **2-character:** `==`, `!=`, `<=`, `>=`, `&&`, `||`, `<<`, `>>`, `->`, `=>`, `..`, `+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`
- **3-character:** `<<=`, `>>=`, `..=`

---

## 3. Operator Precedence Table (Pratt Parser)

Binding powers (`lbp`, `rbp`) are ordered from **lowest to highest**. Left-associative operators use `rbp = lbp + 1`; right-associative operators use `rbp = lbp`.

| Level | `lbp` | Operators | Assoc. | Description |
| :---: | :---: | :--- | :---: | :--- |
| 1 | 10 | `=`, `+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=`, `>>=` | Right | Assignment (statement position only, not arbitrary sub-expression) |
| 2 | 20 | `..`, `..=` | Non-assoc. | Range (used in `for .. in` / patterns) |
| 3 | 30 | `\|\|` | Left | Logical OR (*short-circuit*) |
| 4 | 40 | `&&` | Left | Logical AND (*short-circuit*) |
| 5 | 50 | `==`, `!=`, `<`, `<=`, `>`, `>=` | Non-assoc. | Comparison (prevents ambiguous chaining `a < b < c`) |
| 6 | 60 | `\|` | Left | Bitwise OR |
| 7 | 70 | `^` | Left | Bitwise XOR |
| 8 | 80 | `&` | Left | Bitwise AND |
| 9 | 90 | `<<`, `>>` | Left | Bit shift |
| 10 | 100 | `+`, `-` | Left | Addition & subtraction |
| 11 | 110 | `*`, `/`, `%` | Left | Multiplication, division, modulo |
| 12 | 120 | `as` | Left | Explicit type cast (`expr as Type`) |
| 13 | 130 | `-`, `!`, `~`, `&`, `*` *(prefix)* | Right | Negation, logical NOT, bitwise NOT, address-of, deref |
| 14 | 140 | `()`, `[]`, `.field`, `?` *(postfix)* | Left | Call, indexing, field/namespace access |

> **Current compiler note:** `if` and `match` are implemented as **statements** (not RHS expressions) in compiler `v7.4.0`.

---

## 4. Formal EBNF Grammar

Notation: `=` definition, `|` alternative, `[ x ]` optional (0..1), `{ x }` repetition (0..N), `"..."` literal token.

### 4.1 Logic & Module Grammar (`*.cz`)

```ebnf
cz_file         = { top_item } EOF ;

top_item        = cond_directive
                | use_decl
                | extern_fn_decl
                | fn_decl
                | const_decl
                | state_decl
                | struct_decl
                | enum_decl
                | event_handler
                ;

(* Conditional compilation — Phase 2 *)
cond_directive  = "#" "if" cond_expr { top_item }
                  { "#" "elif" cond_expr { top_item } }
                  [ "#" "else" { top_item } ]
                  "#" "endif" ;
cond_expr       = "target" "." IDENT ( "==" | "!=" ) STRING ;

(* Module & visual layout imports *)
use_decl        = "use" "ui" STRING term
                | "use" path [ "as" IDENT ] term ;
path            = IDENT { "." IDENT } ;

(* Single-line FFI declaration *)
extern_fn_decl  = "extern" STRING "fn" IDENT "(" [ param_list ] ")" [ "->" type ] term ;

(* Functions *)
fn_decl         = "fn" IDENT "(" [ param_list ] ")" [ "->" type ] block ;
param_list      = param { "," param } [ "," ] ;
param           = IDENT ":" type ;

(* Constants & reactive state *)
const_decl      = "const" IDENT [ ":" type ] "=" expr term ;
state_decl      = "state" IDENT [ ":" type ] "=" expr term ;

(* Struct & packed struct — Phase 2 *)
struct_decl     = [ "packed" ] "struct" IDENT "{" { field_decl } "}" ;
field_decl      = IDENT ":" type [ "," | term ] ;

(* Enum (tagged union) — Phase 2 *)
enum_decl       = "enum" IDENT "{" { enum_variant } "}" ;
enum_variant    = IDENT [ "(" type_list ")" ] [ "," | term ] ;
type_list       = type { "," type } [ "," ] ;

(* Detached event binding — Phase 4 *)
event_handler   = "on" path block ;
(* Example: on Main.load { ... } or on Main.btnRead.click { ... } *)

(* Types *)
type            = "?" type
                | "*" type
                | "[" [ INT ] "]" type
                | IDENT [ "<" type_list ">" ]
                ;

(* Statements & Blocks *)
block           = "{" { stmt } "}" ;
stmt            = let_stmt
                | const_decl
                | return_stmt
                | defer_stmt
                | if_stmt
                | match_stmt
                | while_stmt
                | for_stmt
                | asm_stmt
                | break_stmt
                | continue_stmt
                | expr_or_assign_stmt
                | block
                ;

let_stmt        = ( "let" | "var" ) IDENT [ ":" type ] "=" expr term ;
return_stmt     = "return" [ expr ] term ;
defer_stmt      = "defer" ( block | expr term ) ;
if_stmt         = "if" expr block [ "else" ( if_stmt | block ) ] ;
while_stmt      = "while" expr block ;
for_stmt        = "for" IDENT "in" expr block ;
break_stmt      = "break" term ;
continue_stmt   = "continue" term ;

match_stmt      = "match" expr "{" { match_arm } "}" ;
match_arm       = pattern "=>" ( block | expr [ "," | term ] ) ;
pattern         = "_"
                | IDENT [ "(" pattern_list ")" ]
                | literal
                ;
pattern_list    = pattern { "," pattern } [ "," ] ;

asm_stmt        = "asm" "{" RAW_ASM_TOKENS "}" ;

expr_or_assign_stmt = expr [ assign_op expr ] term ;
assign_op       = "=" | "+=" | "-=" | "*=" | "/=" | "%="
                | "&=" | "|=" | "^=" | "<<=" | ">>=" ;

(* Expressions (precedence handled by Pratt Parser, Section 3) *)
expr            = prefix_or_primary { postfix_or_infix } ;
primary         = literal
                | IDENT [ struct_lit_body ]
                | "sizeof" "(" type ")"
                | "(" expr ")"
                ;
struct_lit_body = "{" [ struct_lit_item { "," struct_lit_item } [ "," ] ] "}" ;
struct_lit_item = IDENT ":" expr ;
arg_list        = arg { "," arg } [ "," ] ;
arg             = [ IDENT ":" ] expr ;   (* supports named arguments *)

literal         = INT | FLOAT | STRING | INTERP_STRING | CHAR | "true" | "false" | "null" ;
term            = ";" | NEWLINE_IMPLICIT | (* immediately before "}" *) ;
```

> **Disambiguating `IDENT struct_lit_body`:** so `if cond { ... }` and `while cond { ... }` are not parsed as struct literal `cond{ ... }`, the parser disables struct literal syntax inside `if`, `while`, `for`, and `match` headers (same rule as Go/Rust).

### 4.2 Pure Visual Interface Grammar (`*.czi`, Phase 4)

Free of imperative statements (`if`, `while`, `let`, `var`, `return`, function calls, assignments).

```ebnf
czi_file        = { czi_top_decl } EOF ;

czi_top_decl    = window_decl | component_decl ;

window_decl     = "window" IDENT [ "(" [ prop_list ] ")" ] czi_block ;
component_decl  = "component" IDENT [ "(" [ prop_list ] ")" ] czi_block ;

czi_block       = "{" { ui_node } "}" ;
ui_node         = IDENT [ "(" [ prop_list ] ")" ] ( czi_block | term ) ;

prop_list       = prop { "," prop } [ "," ] ;
prop            = IDENT ":" prop_value ;

prop_value      = STRING
                | INT
                | FLOAT
                | "true" | "false"
                | COLOR_HEX        (* #RRGGBB or #RRGGBBAA *)
                | IDENT            (* visual enum / id: dark, bold, lblTemp, etc. *)
                ;
```

> **Visual Form Designer invariant:** Every `*.czi` node can *round-trip* (`parse -> AST -> print`) without touching `*.cz`. `id: <IDENT>` must be unique within a `window`/`component` (`CZ041`).

---

## 5. Diagnostic Code Catalog (`CZxxx`)

Required output format: one headline plus source line & column caret snippet:

```text
error[CZ021]: type mismatch: expected 'u32', found 'str'
  --> examples/hello.cz:12:24
   |
12 |     WriteFile(h, msg, msg, &written, null)
   |                        ^^^
```

### 5.1 Errors (`CZ001`–`CZ099`)

| Range | Module | Codes & Meanings |
| :--- | :--- | :--- |
| `CZ001`–`CZ019` | Lexer & Parser | `CZ001` unknown token/character<br>`CZ002` unterminated string/char<br>`CZ003` invalid escape sequence<br>`CZ004` unterminated block comment<br>`CZ005` invalid numeric/color literal<br>`CZ010` unexpected syntax token<br>`CZ011` missing delimiter (`)`, `}`, `]`, `,`, `:`)<br>`CZ012` invalid expression<br>`CZ013` imperative construct disallowed inside `*.czi`<br>`CZ014` unbalanced `#if`/`#elif`/`#else`/`#endif` directive |
| `CZ020`–`CZ049` | Sema, Type & Binding | `CZ020` undeclared symbol/variable<br>`CZ021` type mismatch<br>`CZ022` duplicate symbol in same scope<br>`CZ023` mutation of immutable symbol (`let`/`const`)<br>`CZ024` argument count / named argument mismatch<br>`CZ025` non-void function missing return path<br>`CZ026` `break`/`continue` outside loop<br>`CZ027` unknown type<br>`CZ028` literal out of target range<br>`CZ029` invalid operator for operand type<br>`CZ030` disallowed `as` cast<br>`CZ031` invalid dereference / address-of<br>`CZ032` unknown struct/slice field<br>`CZ033` non-exhaustive `match`<br>`CZ034` invalid or conflicting CLI/GUI entry point<br>`CZ040` `*.czi` / module file not found<br>`CZ041` duplicate control `id` inside `window`/`component`<br>`CZ042` `on Window.id.event` targets missing window/id/event<br>`CZ043` unknown UI property or wrong value type |
| `CZ050`–`CZ069` | IR & Backend | `CZ050` unsupported target platform<br>`CZ051` unimplemented feature for phase/backend<br>`CZ052` invalid IR instruction (internal compiler error)<br>`CZ053` `extern` / ABI boundary violation<br>`CZ054` invalid instruction inside `asm` block |
| `CZ070`–`CZ089` | Driver & I/O | `CZ070` source file missing or unreadable<br>`CZ071` invalid file extension (`*.cz` and `*.czi` only)<br>`CZ072` unknown CLI flag or invalid flag combination<br>`CZ073` assembler (`nasm`/`fasm`/`ml64`) not found<br>`CZ074` linker (`lld-link`/`link`) not found<br>`CZ075` assembler or linker execution failure<br>`CZ076` failed writing output binary (or invalid `--icon=` `.ico`) |

### 5.2 Warnings (`CZ100`–`CZ199`)

| Code | Meaning |
| :--- | :--- |
| `CZ100` | Unused local variable or parameter |
| `CZ101` | Unreachable code after `return`/`break`/`continue` |
| `CZ102` | Unused private function |
| `CZ103` | Local variable shadows an outer-scope declaration |
| `CZ104` | Interactive control (e.g. `button`) has no `on` handler |
| `CZ105` | GUI file (`use ui`) defines `fn main()` — bypasses `cz_ui_run()` in `--direct` mode *(added in `v7.2.0`)* |

---

## 6. Architecture Contracts & ADRs (Summary)

### ADR-001: `backend.h` Contract & ABI Isolation
- Frontend (`src/frontend/`) and IR (`src/ir/`) must **not** mention physical register names (`RCX`, `RDX`, `RDI`, `X0`, etc.), shadow space sizes, or PE/ELF details.
- Every backend implements the uniform contract:
  - `target_name` (`"win-x64"`, `"linux-x64"`, etc.)
  - `emit(const IrModule *mod, const BackendOpts *opts, StrBuf *out_asm, DiagList *diags) -> bool`
- In **v0.1**, virtual IR values lower to stack slots `[rbp - offset]` via `RAX` (later augmented with linear-scan regalloc in `src/backend/regalloc.c`).

### ADR-002: Two-Extension Discipline & `*.czi` Semantics
- Official source extensions are strictly `*.cz` and `*.czi`. Reusable UI components use `component` inside `*.czi`.
- `*.czi` is imported via `use ui "path.czi"` or run standalone (`cz run main.czi`).

### ADR-003: Bootstrap Toolchain & Assembler/Linker Strategy (Initial Audit)
Local environment audit findings (2026-12-29):
- **Available:** MSVC 14.52.37025 (`cl.exe`, `link.exe`, `ml64.exe`) + Windows SDK `10.0.26100.0`, `zig 0.17.1`, `git`, `python 3.10`, `node`.
- **Missing / broken at audit time:** `clang.exe` / `lld-link.exe` failed to launch; `nasm` and `fasm` were not installed.

**Architectural decision:**
1. Bootstrap compiler source is pure **standard C11/C17** so both `cl.exe /std:c11` and `zig cc -std=c11` compile it cleanly.
2. External assembly syntax in `emit_x64_win.c` uses **NASM (Intel syntax)** (with `--asm=ml64` dialect support).
3. *(Superseded as default in `v2.x+`)* Direct zero-tool binary emission (`--direct`) now handles PE64, PE32, PE64 ARM64, ELF64 x64, ELF32 x86, ELF64 ARM64, and Wasm32 without external assemblers or linkers.

### ADR-004: v0.1 Core Semantics (`str`, Pointers, `defer`, Win64 ABI)
- `str` is a `{ ptr: *u8, len: usize }` pair (16 bytes on 64-bit). `.ptr` and `.len` are built-in fields.
- String literals are stored null-terminated in `.rdata` for C/Win32 interop, while `str.len` excludes the trailing `\0`.
- On Windows x64 (`win-x64`): first 4 integer/pointer args go in `RCX`, `RDX`, `R8`, `R9`; 5th+ go on stack `[rsp + 32 + 8*(i-4)]`; 32-byte shadow space and 16-byte stack alignment required before every `call`. `_start` invokes `fn main()` and exits via `ExitProcess`.
- `defer` executes LIFO on every `return` and scope exit.

### ADR-005: Low-Level Typed IR v0.1 Contract
Each `IrInstr` is Three-Address Code: `{ op, type, dst, a, b, sym_or_meta }`.
- **Allocation & Memory:** `ALLOC_STACK`, `LOAD`, `STORE`, `ADDR_OF`, `FIELD_PTR`, `INDEX_PTR`, `CAST`, `SIZEOF`
- **Constants & Arithmetic:** `CONST_INT`, `CONST_FLOAT`, `CONST_STR`, `ADD`, `SUB`, `MUL`, `DIV`, `MOD`, `NEG`
- **Bitwise & Comparisons:** `AND`, `OR`, `XOR`, `NOT`, `SHL`, `SHR`, `CMP_EQ`, `CMP_NE`, `CMP_LT`, `CMP_LE`, `CMP_GT`, `CMP_GE`
- **Control Flow:** `LABEL`, `JMP`, `JMP_IF`, `JMP_UNLESS`, `RET`
- **Calls:** `CALL`, `EXTERN_CALL` (stores `lib_name` & `sym_name` for import tables)
- **UI (Phase 4):** `UI_MARK_DIRTY`

### ADR-006: Single Blueprint
`rencana_blueprint_cz_lang.md` serves as the single parent blueprint document (no duplicate `PLAN.md`). Frozen technical specs live in `docs/SPEC_v0.1.md`.

---

## 7. Phase Gates

| Transition | Measurable Exit Criteria |
| :--- | :--- |
| **Phase 0 → Phase 1** | (1) `docs/SPEC_v0.1.md` complete with no duplicate `CZxxx` codes; (2) 4 reference examples (`examples/hello.cz`, `examples/serial_reader.cz`, `examples/ui_counter/main.czi`, `examples/ui_counter/main.cz`) 100% consistent with EBNF and the 2-extension rule; (3) local toolchain strategy and Git init approved. |
| **Phase 1 → Phase 2** | `cz.exe` builds cleanly with zero warnings (`-Wall`/`/W4`) from pure C11; `cz emit-asm examples/hello.cz` emits valid x64 assembly (32B shadow space, 16B alignment, `ExitProcess`); `examples/hello.cz` compiles to a console `.exe` printing `"Halo dari Cz-lang!\n"` with exit code `0`; failing cases emit exact `CZxxx`, line, and column diagnostics. |
