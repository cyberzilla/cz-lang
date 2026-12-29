# Spesifikasi Formal Cz-lang (v0.1 – Fondasi Fase 0)

- **Status:** Beku untuk Fase 0 (acuan implementasi bootstrap Fase 1–4)
- **Blueprint Induk:** [rencana_blueprint_cz_lang.md](../rencana_blueprint_cz_lang.md)
- **Bahasa Host Bootstrap:** C11/C17 murni (*zero-dependency*)
- **Encoding Sumber:** UTF-8 tanpa BOM, baris diakhiri LF atau CRLF

> **Disiplin fase:** Dokumen ini mengunci tata bahasa menyeluruh untuk `*.cz` dan `*.czi` agar *lexer* dan *parser* tidak perlu dirombak antar fase. Tabel cakupan pada Bagian 1 membatasi fitur apa saja yang wajib hidup di **v0.1 (Fase 1)** versus fase berikutnya.

---

## 1. Cakupan Fitur per Fase (Anti Feature Creep)

| Fitur | Fase 1 (`v0.1` CLI) | Fase 2 (`v0.2`) | Fase 3 (`v0.3`) | Fase 4 (`v0.4` UI) |
| :--- | :---: | :---: | :---: | :---: |
| `fn`, `extern`, `return`, `let`, `var`, `const` | Wajib | Wajib | Wajib | Wajib |
| `if`/`else`, `while`, `break`, `continue` | Wajib | Wajib | Wajib | Wajib |
| Tipe: `i64`, `i32`, `u32`, `u8`, `usize`, `bool`, `str`, `ptr`, `*T`, `void` | Wajib | Wajib | Wajib | Wajib |
| Akses field slice built-in `.ptr` / `.len`, `&x`, `*p`, cast `as` | Wajib | Wajib | Wajib | Wajib |
| Operator aritmatika, perbandingan, logika, bitwise, assignment | Wajib | Wajib | Wajib | Wajib |
| `i8`, `i16`, `u16`, `u64`, `isize`, `f32`, `f64`, `[N]T`, `[]T` | — | Wajib | Wajib | Wajib |
| `struct`, `packed struct`, `sizeof`, `enum`, `match`, `?T`, `Result<T, E>` | — | Wajib | Wajib | Wajib |
| `defer`, `for .. in`, interpolasi string `"{expr}"`, `#if`/`#elif`/`#endif` | — | Wajib | Wajib | Wajib |
| Blok `asm { ... }`, `std/mem.cz`, `std/sys.cz`, `std/fs.cz`, `std/device.cz` | — | — | Wajib | Wajib |
| `*.czi`, `use ui`, `window`, `component`, `state`, `on Window.id.event`, `UI_MARK_DIRTY` | — | — | — | Wajib |

---

## 2. Aturan Leksikal (Dipakai Bersama `*.cz` & `*.czi`)

### 2.1 Whitespace, Statement Terminator, & Komentar
- Spasi (`' '`, `'\t'`, `'\r'`) diabaikan.
- **Semicolon (`;`) opsional:** akhir baris (`'\n'`) bertindak sebagai *implicit terminator* **kecuali** token terakhir adalah operator biner/unary terbuka, koma `,`, titik `.`, titik dua `:`, `=`, `(`, `[`, `{`, `=>`, atau `->`. *Implicit terminator* tidak disisipkan di dalam tanda kurung `(...)` atau `[...]`.
- Komentar baris: `// ...` hingga akhir baris.
- Komentar blok: `/* ... */` (mendukung *nesting* agar blok kode berkomentar aman).

### 2.2 Identifier
- Pola: `[A-Za-z_][A-Za-z0-9_]*` (ASCII identifier untuk kepastian ABI & linker; teks string & komentar tetap UTF-8 penuh).
- Peka huruf besar/kecil (*case-sensitive*).

### 2.3 Literal
- **Integer:** desimal (`42`, `1_000`), heksadesimal (`0xFF`, `0xFFFFFFF5`), biner (`0b1010_0101`). Pemisah `_` boleh di antara digit.
  - Default inferensi: `i64` (integer bertanda) atau menyesuaikan tipe konteks eksplisit (`u32`, `u8`, dll.) dengan validasi rentang di `sema` (`CZ028`).
- **Float:** `3.14`, `1.0e-5`, `0.5_0`. Default inferensi: `f64`.
- **String (`"..."`):** UTF-8; mendukung escape `\n`, `\r`, `\t`, `\\`, `\"`, `\'`, `\0`, `\xHH`, `\u{HHHH}`.
  - **Interpolasi (aktif Fase 2):** `{expr}` di dalam string dipecah lexer menjadi token `TOK_STR_PART` dan ekspresi sisipan. Literal kurung kurawal ditulis `{{` dan `}}`.
- **Char/Byte (`'a'`):** menghasilkan nilai karakter Unicode (`u32`) atau `u8` bila konteks/ASCII.
- **Color Literal (`#RRGGBB` / `#RRGGBBAA`):** khusus mode leksikal `*.czi` (menghindari bentrok dengan direktif `#if` / `#elif` / `#endif` di `*.cz`).
  - Di `*.cz`, karakter `#` di awal baris hanya valid untuk direktif `#if`, `#elif`, `#else`, `#endif`.
  - Di `*.czi`, `#` selalu memulai color literal 6 atau 8 digit hex.

### 2.4 Daftar Keyword v0.1 (Terkunci — 30 Keyword)

| Kategori | Keyword |
| :--- | :--- |
| Deklarasi & Modul | `fn`, `extern`, `let`, `var`, `const`, `struct`, `packed`, `enum`, `use` |
| Alur Kontrol | `return`, `if`, `else`, `match`, `while`, `for`, `in`, `break`, `continue`, `defer` |
| Literal & Operator Kata | `true`, `false`, `null`, `as`, `sizeof`, `asm` |
| UI & Reaktivitas (`*.cz` / `*.czi`) | `ui`, `window`, `component`, `state`, `on` |

> *Total 30 keyword inti persis blueprint:*
> `fn`, `extern`, `return`, `let`, `var`, `const`, `struct`, `packed`, `enum`,
> `if`, `else`, `match`, `while`, `for`, `in`, `break`, `continue`, `defer`,
> `true`, `false`, `null`, `as`, `sizeof`, `asm`,
> `use`, `ui`, `window`, `component`, `state`, `on`.
>
> (Angka di judul dikoreksi ke **30** agar sinkron dengan daftar blueprint.)

### 2.5 Identifier Cadangan (Bukan Keyword Keras)
- **Tipe primitif:** `i8`, `i16`, `i32`, `i64`, `isize`, `u8`, `u16`, `u32`, `u64`, `usize`, `f32`, `f64`, `bool`, `str`, `ptr`, `void`. (Diproses di *symbol table* awal oleh `sema`, sehingga tabel keyword lexer tetap ringkas.)
- **Tipe & konstruktor bawaan (Fase 2):** `Option`, `Result`, `Some`, `None`, `Ok`, `Err`.
- **Reserved untuk masa depan (dilarang sebagai nama user baru di `sema`? Tidak — cukup dicadangkan di dokumentasi):** `trait`, `protocol` (untuk kontrak tipe OOP/polimorfisme agar tidak pernah menabrak makna `*.czi`).

### 2.6 Token Operator & Delimiter
- **1 karakter:** `+`, `-`, `*`, `/`, `%`, `&`, `|`, `^`, `~`, `!`, `<`, `>`, `=`, `.`, `,`, `:`, `;`, `?`, `(`, `)`, `{`, `}`, `[`, `]`, `#`
- **2 karakter:** `==`, `!=`, `<=`, `>=`, `&&`, `||`, `<<`, `>>`, `->`, `=>`, `..`, `+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`
- **3 karakter:** `<<=`, `>>=`, `..=`

---

## 3. Tabel Presedensi Operator (Pratt Parser)

Binding power (`lbp`, `rbp`) diurutkan dari **terendah ke tertinggi**. Operator *left-associative* memakai `rbp = lbp + 1`; *right-associative* memakai `rbp = lbp`.

| Level | `lbp` | Operator | Asosiatif | Deskripsi |
| :---: | :---: | :--- | :---: | :--- |
| 1 | 10 | `=`, `+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=`, `>>=` | Kanan | Assignment (hanya di posisi *statement*, bukan sub-ekspresi bebas) |
| 2 | 20 | `..`, `..=` | Non-asos. | Range (dipakai di `for .. in` / pattern) |
| 3 | 30 | `\|\|` | Kiri | Logical OR (*short-circuit*) |
| 4 | 40 | `&&` | Kiri | Logical AND (*short-circuit*) |
| 5 | 50 | `==`, `!=`, `<`, `<=`, `>`, `>=` | Non-asos. | Perbandingan (mencegah chaining ambigu `a < b < c`) |
| 6 | 60 | `\|` | Kiri | Bitwise OR |
| 7 | 70 | `^` | Kiri | Bitwise XOR |
| 8 | 80 | `&` | Kiri | Bitwise AND |
| 9 | 90 | `<<`, `>>` | Kiri | Bit shift |
| 10 | 100 | `+`, `-` | Kiri | Penjumlahan & pengurangan |
| 11 | 110 | `*`, `/`, `%` | Kiri | Perkalian, pembagian, modulo |
| 12 | 120 | `as` | Kiri | Konversi tipe eksplisit (`expr as Type`) |
| 13 | 130 | `-`, `!`, `~`, `&`, `*` *(prefix)* | Kanan | Negasi, logika NOT, bitwise NOT, address-of, deref |
| 14 | 140 | `()`, `[]`, `.field`, `?` *(postfix try/unwrap?)* | Kiri | Call, index, akses field/namespace, *(postfix `?` dicadangkan Fase 2)* |

> **Aturan parser ekspresi:** `if`, `match`, `{ ... }` dapat diposisikan sebagai *expression* pada konteks RHS (`let x = ...`) mulai Fase 2. Pada v0.1, `if` dan `while` adalah *statement*.

---

## 4. Grammar Formal EBNF

Notasi: `=` definisi, `|` alternatif, `[ x ]` opsional (0..1), `{ x }` pengulangan (0..N), `"..."` token literal.

### 4.1 Grammar Logika & Modul (`*.cz`)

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

(* Kompilasi bersyarat — Fase 2 *)
cond_directive  = "#" "if" cond_expr { top_item }
                  { "#" "elif" cond_expr { top_item } }
                  [ "#" "else" { top_item } ]
                  "#" "endif" ;
cond_expr       = "target" "." IDENT ( "==" | "!=" ) STRING ;

(* Impor modul & layout visual *)
use_decl        = "use" "ui" STRING term
                | "use" path [ "as" IDENT ] term ;
path            = IDENT { "." IDENT } ;

(* Deklarasi FFI satu baris *)
extern_fn_decl  = "extern" STRING "fn" IDENT "(" [ param_list ] ")" [ "->" type ] term ;

(* Fungsi *)
fn_decl         = "fn" IDENT "(" [ param_list ] ")" [ "->" type ] block ;
param_list      = param { "," param } [ "," ] ;
param           = IDENT ":" type ;

(* Konstanta & state reaktif *)
const_decl      = "const" IDENT [ ":" type ] "=" expr term ;
state_decl      = "state" IDENT [ ":" type ] "=" expr term ;

(* Struct & packed struct — Fase 2 *)
struct_decl     = [ "packed" ] "struct" IDENT "{" { field_decl } "}" ;
field_decl      = IDENT ":" type [ "," | term ] ;

(* Enum (tagged union) — Fase 2 *)
enum_decl       = "enum" IDENT "{" { enum_variant } "}" ;
enum_variant    = IDENT [ "(" type_list ")" ] [ "," | term ] ;
type_list       = type { "," type } [ "," ] ;

(* Event binding terpisah — Fase 4 *)
event_handler   = "on" path block ;
(* Contoh: on Main.load { ... } atau on Main.btnBaca.click { ... } *)

(* Tipe *)
type            = "?" type
                | "*" type
                | "[" [ INT ] "]" type
                | IDENT [ "<" type_list ">" ]
                ;

(* Statement & Block *)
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

(* Ekspresi (urutan prioritas diatur Pratt Parser, Bagian 3) *)
expr            = prefix_or_primary { postfix_or_infix } ;
primary         = literal
                | IDENT [ struct_lit_body ]
                | "sizeof" "(" type ")"
                | "(" expr ")"
                ;
struct_lit_body = "{" [ struct_lit_item { "," struct_lit_item } [ "," ] ] "}" ;
struct_lit_item = IDENT ":" expr ;
arg_list        = arg { "," arg } [ "," ] ;
arg             = [ IDENT ":" ] expr ;   (* mendukung named arguments *)

literal         = INT | FLOAT | STRING | INTERP_STRING | CHAR | "true" | "false" | "null" ;
term            = ";" | NEWLINE_IMPLICIT | (* tepat sebelum "}" *) ;
```

> **Catatan disambiguasi `IDENT struct_lit_body`:** agar `if cond { ... }` dan `while cond { ... }` tidak salah dibaca sebagai struct literal `cond{ ... }`, parser mematikan *struct literal syntax* pada posisi kondisi header `if`, `while`, `for`, `match` (sama seperti aturan Go/Rust).

### 4.2 Grammar Antarmuka Visual Murni (`*.czi`, Fase 4)

Bebas dari statement imperatif (`if`, `while`, `let`, `var`, `return`, pemanggilan fungsi, assignment).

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
                | COLOR_HEX        (* #RRGGBB atau #RRGGBBAA *)
                | IDENT            (* enum visual/id: dark, bold, lblSuhu, dll. *)
                ;
```

> **Invarian *Visual Form Designer*:** Setiap node `*.czi` dapat di-*round-trip* (`parse -> AST -> print`) tanpa menyentuh `*.cz`. `id: <IDENT>` wajib unik di dalam satu `window`/`component` (divalidasi di `sema`: `CZ041`).

---

## 5. Katalog Kode Diagnostik (`CZxxx`)

Format output wajib satu baris utama + cuplikan baris & kolom:

```text
error[CZ021]: tipe tidak cocok: mengharapkan 'u32', ditemukan 'str'
  --> examples/hello.cz:12:24
   |
12 |     WriteFile(h, msg, msg, &written, null)
   |                        ^^^
```

### 5.1 Error (`CZ001`–`CZ099`)

| Rentang | Modul | Kode & Makna |
| :--- | :--- | :--- |
| `CZ001`–`CZ019` | Lexer & Parser | `CZ001` token/karakter tidak dikenal<br>`CZ002` string/char tidak ditutup<br>`CZ003` escape sequence tidak valid<br>`CZ004` komentar blok tidak ditutup<br>`CZ005` format angka/color literal tidak valid<br>`CZ010` sintaks tidak terduga (token tak cocok grammar)<br>`CZ011` delimiter hilang (`)`, `}`, `]`, `,`, `:`)<br>`CZ012` ekspresi tidak valid<br>`CZ013` konstruksi imperatif dilarang di dalam `*.czi`<br>`CZ014` direktif `#if`/`#elif`/`#else`/`#endif` tidak seimbang |
| `CZ020`–`CZ049` | Sema, Type, & Binding | `CZ020` simbol/variabel tidak dideklarasikan<br>`CZ021` tipe tidak cocok<br>`CZ022` duplikasi deklarasi simbol dalam scope sama<br>`CZ023` mutasi pada simbol immutable (`let`/`const`)<br>`CZ024` jumlah argumen tidak cocok<br>`CZ025` fungsi non-void tidak mengembalikan nilai di semua jalur<br>`CZ026` `break`/`continue` di luar loop<br>`CZ027` tipe tidak dikenal<br>`CZ028` nilai literal di luar rentang tipe target<br>`CZ029` operator tidak valid untuk tipe operand<br>`CZ030` konversi `as` tidak diizinkan<br>`CZ031` dereferensi/address-of tidak valid<br>`CZ032` field tidak ditemukan pada struct/slice<br>`CZ033` `match` tidak menyeluruh (*non-exhaustive*)<br>`CZ034` titik masuk ganda atau tidak valid (konflik mode CLI/GUI)<br>`CZ040` file `*.czi` tidak ditemukan<br>`CZ041` duplikasi `id` kontrol di `window`/`component`<br>`CZ042` binding `on Window.id.event` merujuk ke window/id/event yang tidak ada<br>`CZ043` properti UI tidak dikenal atau tipe nilai salah |
| `CZ050`–`CZ069` | IR & Backend | `CZ050` target platform belum didukung<br>`CZ051` fitur belum diimplementasikan pada fase/backend ini<br>`CZ052` instruksi IR tidak valid (kesalahan internal compiler)<br>`CZ053` pelanggaran batas `extern` / ABI (nama library/simbol kosong)<br>`CZ054` instruksi di dalam blok `asm` tidak valid |
| `CZ070`–`CZ089` | Driver & I/O | `CZ070` file sumber tidak ditemukan atau gagal dibaca<br>`CZ071` ekstensi file tidak valid (hanya `*.cz` dan `*.czi`)<br>`CZ072` argumen CLI tidak dikenal atau kombinasi flag tidak valid<br>`CZ073` assembler (`nasm`/`fasm`/`ml64`) tidak ditemukan<br>`CZ074` linker (`lld-link`/`link`) tidak ditemukan<br>`CZ075` kegagalan eksekusi assembler atau linker<br>`CZ076` gagal menulis output `.asm` / `.obj` / `.exe` |

### 5.2 Warning (`CZ100`–`CZ199`)

| Kode | Makna |
| :--- | :--- |
| `CZ100` | Variabel lokal atau parameter tidak pernah digunakan |
| `CZ101` | Kode tidak terjangkau (*unreachable*) setelah `return`/`break`/`continue` |
| `CZ102` | Fungsi privat tidak pernah dipanggil |
| `CZ103` | Shadowing nama variabel di scope dalam |
| `CZ104` | Kontrol interaktif (mis. `button`) belum memiliki handler `on` (opsional / mode rilis) |

---

## 6. Kontrak Arsitektur & ADR Ringkas

### ADR-001: Kontrak `backend.h` & Isolasi ABI
- Frontend (`src/frontend/`) dan IR (`src/ir/`) **dilarang** mengandung nama register fisik (`RCX`, `RDX`, `RDI`, `X0`, dll.), ukuran *shadow space*, maupun format PE/ELF.
- Seluruh backend mengimplementasikan kontrak seragam:
  - `target_name` (`"win-x64"`, `"linux-x64"`, dst.)
  - `emit(const IrModule *mod, const BackendOpts *opts, StrBuf *out_asm, DiagList *diags) -> bool`
- Pada **v0.1**, tiap nilai virtual IR dialokasikan ke slot stack `[rbp - offset]` dan dievaluasi lewat akumulator `RAX` (stack-allocated lowering untuk kemudahan audit `cz emit-asm`).

### ADR-002: Disiplin 2 Ekstensi & Semantik `*.czi`
- Ekstensi sumber resmi hanya `*.cz` dan `*.czi`. Komponen UI reusable memakai `component` di dalam `*.czi`, bukan ekstensi baru.
- `*.czi` hanya boleh diimpor via `use ui "path.czi"`. Jika dijalankan mandiri (`cz run main.czi` di Fase 4), driver membuat stub entry otomatis tanpa menuntut file `*.cz`.

### ADR-003: Strategi Toolchain Bootstrap & Assembler/Linker (Berdasarkan Audit Mesin)
Temuan audit lingkungan lokal (2026-12-29):
- **Tersedia & berfungsi:**
  - MSVC 14.52.37025 (`cl.exe`, `link.exe`, `ml64.exe`) + Windows SDK `10.0.26100.0` (`kernel32.lib`)
  - `zig 0.17.1` (`C:\zig-x86_64-windows-0.17.1\zig.exe`)
  - `git`, `python 3.10`, `node`
- **Bermasalah / belum terpasang:**
  - `C:\Program Files\LLVM\bin\clang.exe` dan `lld-link.exe` gagal dijalankan ("not a valid application for this OS platform").
  - `nasm` dan `fasm` belum terpasang di mesin ini.

**Keputusan arsitektur:**
1. Source compiler bootstrap ditulis **C11/C17 standar murni** agar dapat dikompilasi baik dengan `cl.exe /std:c11` (MSVC) maupun `zig cc -std=c11` (tanpa mengunci satu vendor compiler host).
2. Format assembly utama di `emit_x64_win.c` tetap **NASM (sintaks Intel)** sesuai blueprint.
3. Di `driver/build.c`, deteksi alat dilakukan eksplisit lewat *toolchain probing* (dengan override flag `--asm=nasm|fasm|ml64` bila kelak diperlukan untuk pengujian lokal sebelum NASM dipasang). Keputusan apakah akan memasang NASM/FASM atau menambah dialek `ml64` sementara dikonfirmasi sebelum implementasi `driver/build.c` di Fase 1.

### ADR-004: Semantik Inti v0.1 (`str`, Pointer, `defer`, ABI Win64)
- `str` direpresentasikan sebagai pasangan `{ ptr: *u8, len: usize }` (16 byte). Akses `s.ptr` (`*u8`) dan `s.len` (`usize`) built-in sejak v0.1 agar FFI langsung ke Win32 `WriteFile` bersih tanpa magic wrapper.
- String literal (`"Halo\n"`) disimpan di section `.rdata` sebagai UTF-8 **null-terminated** (menjaga kompatibilitas C/Win32 bila diperlukan), tetapi `str.len` tidak menghitung byte `\0`.
- Pada Windows x64 (`win-x64`):
  - 4 argumen integer/pointer pertama: `RCX`, `RDX`, `R8`, `R9`; argumen ke-5 dst di stack `[rsp + 32 + 8*(i-4)]`.
  - Wajib *shadow space* 32 byte sebelum setiap `call` dan `RSP % 16 == 0` tepat sebelum `call`.
  - Fungsi `fn main()` yang mengembalikan `i64`/`i32`/`u32` (atau `void`) dipanggil oleh stub entry `_start`, lalu `_start` memanggil `ExitProcess` (bukan `ret`).
- `defer` (Fase 2) dieksekusi LIFO di setiap jalur `return` maupun akhir blok scope.

### ADR-005: Kontrak Low-Level Typed IR v0.1
Setiap `IrInstr` berbentuk Three-Address Code: `{ op, type, dst, a, b, sym_or_meta }`.
- **Alokasi & Memori:** `ALLOC_STACK`, `LOAD`, `STORE`, `ADDR_OF`, `FIELD_PTR`, `INDEX_PTR`, `CAST`, `SIZEOF`
- **Konstanta & Aritmatika:** `CONST_INT`, `CONST_FLOAT`, `CONST_STR`, `ADD`, `SUB`, `MUL`, `DIV`, `MOD`, `NEG`
- **Bitwise & Perbandingan:** `AND`, `OR`, `XOR`, `NOT`, `SHL`, `SHR`, `CMP_EQ`, `CMP_NE`, `CMP_LT`, `CMP_LE`, `CMP_GT`, `CMP_GE`
- **Alur Kontrol:** `LABEL`, `JMP`, `JMP_IF`, `JMP_UNLESS`, `RET`
- **Pemanggilan:** `CALL`, `EXTERN_CALL` (menyimpan pasangan `lib_name` & `sym_name` untuk Import Table)
- **UI (Fase 4):** `UI_MARK_DIRTY`

> Penambahan minimal dibanding daftar blueprint: `ADDR_OF` (untuk operator `&x`) dan `NOT` (untuk unary `!` / `~`) agar lowering v0.1 bebas trik tersembunyi.

### ADR-006: Satu Blueprint Tunggal
`rencana_blueprint_cz_lang.md` adalah dokumen blueprint induk (tidak menduplikasi menjadi `PLAN.md`). Spesifikasi teknis yang dibekukan berada di `docs/SPEC_v0.1.md`.

---

## 7. Gerbang Verifikasi (Phase Gates)

| Transisi | Syarat Lulus Terukur |
| :--- | :--- |
| **Fase 0 → Fase 1** | (1) `docs/SPEC_v0.1.md` lengkap & tanpa kode `CZxxx` duplikat; (2) 4 file contoh referensi (`examples/hello.cz`, `examples/serial_reader.cz`, `examples/ui_counter/main.czi`, `examples/ui_counter/main.cz`) konsisten 100% dengan EBNF dan disiplin 2 ekstensi; (3) keputusan *assembler/linker* lokal dan init Git disetujui. |
| **Fase 1 → Fase 2** | `cz.exe` terbangun bersih tanpa warning (`-Wall`/`/W4`) dari C11 murni; `cz emit-asm examples/hello.cz` menghasilkan Assembly x64 valid (shadow space 32B, align 16B, `ExitProcess`); `examples/hello.cz` terkompilasi ke `.exe` konsol dan mencetak tepat `"Halo dari Cz-lang!\n"` dengan exit code `0`; kasus gagal mengembalikan kode `CZxxx`, baris, & kolom yang tepat. |
