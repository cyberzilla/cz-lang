# Referensi Bahasa Cz-lang (`*.cz`)

Dokumen ini menjelaskan seluruh sintaks, tipe data, aturan scope, dan fitur modern bahasa **Cz-lang** sebagaimana diimplementasikan oleh compiler `v7.4.0`. Untuk grammar EBNF formal awal, lihat juga [SPEC_v0.1.md](SPEC_v0.1.md).

---

## 1. Struktur File & Komentar

- Komentar satu baris menggunakan `// ...` hingga akhir baris.
- Titik koma (`;`) opsional di akhir pernyataan.
- Encoding file sumber wajib **UTF-8**.
- Setiap program CLI wajib memiliki `fn main()` (jika tidak ada dan tidak memakai `use ui`, compiler menghasilkan `error[CZ034]`).
- Program GUI memakai `use ui "file.czi"` dan **tidak** mendefinisikan `fn main()` (lihat [UI_AND_CZI.md](UI_AND_CZI.md)).

## 2. Daftar Keyword (`34` Kata Kunci + Preprocessor)

Seluruh keyword berikut dicadangkan oleh lexer (`src/frontend/lexer.c`):

| Kategori | Keyword |
| :--- | :--- |
| Deklarasi | `fn`, `extern`, `let`, `var`, `const`, `state`, `struct`, `packed`, `enum`, `trait`, `impl` |
| Kontrol Alur | `if`, `else`, `match`, `while`, `for`, `in`, `break`, `continue`, `return`, `defer` |
| Nilai & Tipe | `true`, `false`, `null`, `as`, `sizeof` |
| Modul & UI | `use`, `ui`, `window`, `component`, `on` |
| Tingkat Lanjut | `async`, `await`, `asm` |
| Preprocessor | `#if`, `#elif`, `#else`, `#endif` |

> **Perhatian penamaan:** hindari menggunakan keyword seperti `async`, `state`, `on`, `in`, `use`, atau `ui` sebagai nama file modul (`std.sched` dipakai alih-alih `std.async`), nama variabel, maupun nama field struct.

## 3. Literal & Interpolasi String

- **Integer**: desimal `42`, heksadesimal `0xFF`, biner `0b1010`, dengan pemisah opsional sesuai lexer (`u64` / `i64` range check `error[CZ028]`).
- **Float**: `3.14`, `0.5`, `1.0e-3` (IEEE-754 `f32`/`f64`; invalid memicu `error[CZ005]`).
- **Boolean**: `true`, `false`.
- **Null pointer**: `null`.
- **String UTF-8**: `"Halo dunia\n"` dengan escape `\n`, `\r`, `\t`, `\\`, `\"`, `\0`.
- **String interpolation**: ekspresi di dalam `{...}` dievaluasi otomatis menjadi string pada runtime zero-CRT:
  ```cz
  let nama = "Budi"
  let nilai = 95
  sys.println("Halo {nama}, skor = {nilai}")
  ```
- **Properti built-in `str` / slice**: `.ptr` (pointer byte pertama) dan `.len` (panjang byte).

## 4. Sistem Tipe

### Tipe Primitif

| Tipe | Ukuran | Keterangan |
| :--- | ---: | :--- |
| `i8`, `i16`, `i32`, `i64`, `isize` | 1, 2, 4, 8, ptr | Integer bertanda (*signed*). |
| `u8`, `u16`, `u32`, `u64`, `usize` | 1, 2, 4, 8, ptr | Integer tak bertanda (*unsigned*). |
| `f32`, `f64` | 4, 8 | Floating-point IEEE-754. |
| `bool` | 1 | Boolean (`true` / `false`). |
| `str` | 16 (64-bit) / 8 (32-bit) | Pasangan `{ ptr, len }` UTF-8 non-null-terminated. |
| `ptr` | 8 / 4 | Pointer mentah tak bertipe (mirip `void*`). |
| `void` | 0 | Tidak ada nilai balik (dilarang untuk variabel/field/array `CZ021`/`CZ027`). |

### Tipe Komposit & Generik Bawaan

- **Pointer bertipe**: `*T` (ambil alamat dengan `&x` pada lvalue, dereferensi dengan `*p` — `error[CZ031]`).
- **Array berukuran tetap**: `[N]T` (batas `1 <= N <= 1048576`, `error[CZ028]`).
  - Sintaks inisialisasi wajib menyertakan `=`:
    ```cz
    var a: [4]i32 = [10, 20, 30, 40]
    var z: [8]u8 = [0; 8]
    ```
  - Perhatikan urutan `[N]T` (bukan `[T; N]`).
- **Slice**: `[]T` (pasangan pointer + panjang).
- **Optional & Result bawaan compiler**: `?T`, `Option<T>` (`Some(v)` / `None`), dan `Result<T, E>` (`Ok(v)` / `Err(e)`).
  > Jangan mendeklarasikan ulang `struct Result` / `struct Option` di kode pengguna; untuk wrapper konkret berbasis struct gunakan `ResultI64`, `OptionI64`, `ResultPtr` dari `std.result`.
- **Konversi tipe eksplisit**: `expr as TargetType` (tidak ada konversi implisit yang menghilangkan presisi).
- **Ukuran tipe**: `sizeof(T)`.

## 5. Variabel, Konstanta & State

```cz
const MAX_RETRY: i32 = 3        // wajib literal konstan (error[CZ012])
state counter: i64 = 0          // variabel global statis (reaktif pada UI *.czi)

fn contoh() -> i32 {
    let x: i32 = 10             // immutabel
    var y = 20                  // mutabel, tipe di-infer
    y += x
    return y
}
```

Menutupi (*shadowing*) variabel dari scope luar diperbolehkan tetapi memicu peringatan `warn[CZ103]`.

## 6. Operator

- **Aritmatika**: `+`, `-`, `*`, `/`, `%`, unary `-`.
- **Bitwise**: `&`, `|`, `^`, `~`, `<<`, `>>` (hanya integer, `error[CZ029]`).
- **Perbandingan**: `==`, `!=`, `<`, `<=`, `>`, `>=`.
- **Logika**: `&&`, `||`, `!` (hanya `bool`, `error[CZ029]`).
- **Assignment gabungan**: `=`, `+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=`, `>>=`.
- **Alamat & dereferensi**: `&lvalue`, `*ptr`, indexing `arr[i]`, akses field `s.field` (mendukung *auto-deref* untuk `*Struct`).

## 7. Kontrol Alur

Perhatikan bahwa di Cz-lang `if` dan `match` adalah **statement** (bukan ekspresi penugasan `let x = if ...`).

```cz
fn klasifikasi(n: i32) -> i32 {
    if n < 0 {
        return -1
    } else if n == 0 {
        return 0
    } else {
        return 1
    }
}

fn loop_contoh() -> i64 {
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

## 8. `struct`, `packed struct`, `enum`, dan `match`

```cz
struct Titik {
    x: i64,
    y: i64
}

// Layout rapat tanpa padding (cocok untuk protokol jaringan/hardware/header biner)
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

fn baca_status(s: Status) -> i32 {
    var out: i32 = 0
    match s {
        Idle => { out = 0 }
        Running => { out = 1 }
        Failed(code) => { out = code }
    }
    return out
}
```

`sema` memeriksa kelengkapan (*exhaustiveness*) `match` terhadap seluruh varian `enum` (`Option`/`Result` maupun `enum` kustom). Gunakan `_ => { ... }` untuk cabang wildcard.

## 9. `defer` (Cleanup Deterministik LIFO)

Pernyataan `defer` dijadwalkan untuk berjalan tepat saat keluar dari scope saat ini, dalam urutan **terakhir masuk, pertama keluar (LIFO)** — berlaku untuk akhir blok, `return`, `break`, dan `continue`.

```cz
use std.fs
use std.sys

fn tulis_aman() -> i32 {
    defer sys.println("3. selesai")
    defer sys.println("2. bersih-bersih")
    sys.println("1. mulai")
    return 0
}
```

## 10. Fungsi, Named Arguments, Generik, Trait & Async

```cz
// Named arguments (boleh diacak atau dicampur posisional; salah memicu error[CZ024])
fn sub3(a: i32, b: i32, c: i32) -> i32 {
    return a * 100 + b * 10 + c
}
let n = sub3(c: 3, a: 1, b: 2)   // 123

// Generik struct & fungsi (monomorphization di fase lower_v2)
struct Box<T> { value: T }
fn pick_first<T>(a: T, b: T) -> T { return a }

// Trait & implementasi
struct Item { weight: i64 }
trait Scorer {
    fn score(self: *Item) -> i64
}
impl Scorer for Item {
    fn score(self: *Item) -> i64 { return self.weight * 2 }
}

// Syntax async / await (lowering deterministik; untuk event-loop kooperatif gunakan std.sched)
async fn double_val(x: i64) -> i64 { return x + x }
```

## 11. Sistem Modul (`use`) & Kompilasi Kondisional (`#if`)

- Modul standar tertanam di dalam `cz`: `use std.sys`, `use std.net`, `use std.vec`, dst.
- Modul file lokal relatif terhadap file pemanggil: `use "./helper.cz"` atau `use "sci_math.cz"`.
- Modul antarmuka deklaratif: `use ui "main.czi"`.
- Jika modul tidak ditemukan, compiler melaporkan `error[CZ040]` atau `error[CZ070]`.
- Kompilasi kondisional lintas OS dan arsitektur (`#if` wajib ditutup `#endif`, jika tidak memicu `error[CZ014]`):

```cz
#if target.os == "windows"
extern "kernel32.dll" fn Sleep(ms: u32) -> void
#elif target.os == "linux"
extern "linux" fn cz_linux_nanosleep(req: ptr, rem: ptr) -> i32
#endif
```

Variabel target yang didukung meliputi `target.os` (`"windows"`, `"linux"`, `"wasm"`) dan `target.arch` (`"x64"`, `"x86"`, `"arm64"`, `"wasm32"`).
