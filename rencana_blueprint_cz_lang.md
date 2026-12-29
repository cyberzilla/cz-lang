# Rencana & Blueprint Pengembangan Cz-lang (v0.1 – v1.0)

- **Status:** Perencanaan / Fase 0 (Spesifikasi)
- **Nama Resmi & Repo:** **Cz-lang** (merek singkat: **Cz**, repositori: `cz-lang`)
- **Ekstensi File (Disiplin 2 Ekstensi):**
  - `*.cz` — Logika, modul, utilitas CLI, dan *event handler* (tanpa header `.h` ganda)
  - `*.czi` — **Cz Interface**: deklarasi antarmuka visual (*UI layout*) murni, bebas logika imperatif
- **Compiler & CLI:** `cz` / `cz.exe` (satu biner tunggal dengan subperintah `build`, `run`, `emit-asm`, `test`)
- **Kode Diagnostik Error:** `CZxxx` (contoh: `error[CZ012]: tipe tidak cocok`, `warn[CZ104]: kontrol belum memiliki handler`)
- **Bahasa Host Bootstrap (v0):** C11/C17 murni (*zero-dependency*)
- **Output Kompilasi:** Assembly murni (*native binary*, tanpa VM/CRT berat)
- **Assembler Utama:** NASM (sintaks Intel untuk multi-platform); opsi FASM (khusus Windows x64 tanpa linker terpisah)
- **Target Awal:** Windows x86-64 (PE64 `.exe`)
- **Target Multi-Platform:** Linux x64 (ELF64), ARM64 Linux (ELF64), Android (AArch64), macOS (Mach-O), WebAssembly (opsional)

---

## 1. Visi & Filosofi Desain

**Cz-lang** adalah bahasa pemrograman mandiri (bukan sekadar *dialect* bahasa C) yang dirancang agar mudah ditulis, ringkas, lengkap secara struktur data, memiliki dukungan UI deklaratif modern bergaya *design-first* ala VB6, serta mampu mengakses *hardware* dan API OS secara langsung—dengan *output* akhir berupa biner Assembly yang kecil, cepat, dan mandiri (*offline-first* & *zero-dependency*).

### 1.1 Resep Gabungan Bahasa (DNA Desain)

| Target Fitur | Referensi Utama | DNA yang Diambil | DNA yang Dibuang |
| :--- | :--- | :--- | :--- |
| Mudah & Singkat | Kotlin, Go, Lua | *Type inference* (`let`/`var`), keyword minim, *null-safety* (`?`), *named arguments*, interpolasi string (`"Suhu: {x}"`) | Boilerplate OOP berlapis (gaya Java), indentasi kaku |
| Lengkap & Aman | Rust (konsep inti) | `enum` (*tagged union*), `match` menyeluruh, `Option<T>` / `Result<T, E>` | *Borrow checker* & *lifetime annotation* kompleks |
| Direct ke Device | Zig, C | Pointer mentah (`*T`), `packed struct` (presisi byte/bit), `defer`, blok `asm { ... }` | Header file `.h` ganda, *preprocessor macro* tekstual |
| FFI OS Praktis | VB6 (`Declare`) | Deklarasi pemanggilan `.dll` / *shared library* satu baris tanpa *glue code* C | Runtime COM/OCX eksternal, tipe `Variant` lambat |
| Visual & UI | QML / SwiftUI, VB6 (`.frm`) | File layout murni `*.czi`, pendekatan *design-first* (*event* opsional), *binding* `on Form.id.event` terpisah, *reactive* `state` | *Browser engine* berat (Electron/WebView), *framework* GUI ratusan MB |

### 1.2 Konvensi Ekosistem & Disiplin Ekstensi

Cz-lang menerapkan **disiplin dua ekstensi kode** agar ekosistem tetap bersih bagi *compiler*, *globbing*, dan asosiasi sistem operasi:

| Komponen | Konvensi Penamaan | Peran & Contoh Pemakaian |
| :--- | :--- | :--- |
| Nama Resmi & Repo | **Cz-lang** (`cz-lang`) | Judul proyek, dokumentasi, dan repositori |
| File Logika & Modul | `*.cz` | Padanan `.bas` / `.cls` / kode `.frm` (`main.cz`, `sensor.cz`, `std/ui.cz`) |
| File Antarmuka Visual | `*.czi` (*Cz Interface*) | Padanan bagian desain `.frm` — deklarasi layout murni (`main.czi`). Elemen *reusable UserControl* ditulis sebagai blok `component` di dalam `*.czi` (tidak membuat ekstensi ketiga) |
| CLI Tunggal | `cz` / `cz.exe` | `cz build main.cz --target=win-x64` atau `--mode=cli\|gui` |
| File Manifest *(pasca v0.1)* | `cz.toml` atau `cz.cfg` | Metadata proyek, target *default*, ikon aplikasi |
| Kode Diagnostik | `CZxxx` | `error[CZ001]: token tidak dikenal`, `warn[CZ104]: kontrol belum memiliki handler` |
| Modul Standar | `std/*.cz` | `std/mem.cz`, `std/sys.cz`, `std/fs.cz`, `std/device.cz`, `std/ui.cz` |

> **Catatan definisi baku `.czi`:** Di Cz-lang, istilah *Interface* pada **`*.czi` (*Cz Interface*)** selalu merujuk pada **antarmuka visual (*User Interface layout*)**, bukan kontrak tipe OOP. Jika kelak Cz-lang membutuhkan kontrak tipe/polimorfisme, gunakan keyword `trait` atau `protocol` (bukan `interface`) agar makna tidak pernah bertabrakan.

### 1.3 Prinsip Inti Rekayasa

1. **Satu cara jelas untuk satu tujuan:** Hindari duplikasi fitur (misalnya tidak mencampur `try/catch` dengan `Result`).
2. **Sintaks tingkat tinggi, runtime tipis:** Fitur visual dan reaktivitas `state` / mutasi properti kontrol diselesaikan di tahap kompilasi (*desugaring* / *lowering*), bukan melalui Virtual DOM atau *garbage collector*.
3. **Design-first & ramah *Visual Form Designer*:** File `*.czi` murni berisi deklarasi visual dan properti agar dapat di-*parse* dua arah oleh *Form Designer* tanpa risiko merusak logika di `*.cz`.
4. **Zero-dependency:** Compiler bootstrap `cz.exe` dan biner hasil kompilasi tidak bergantung pada runtime berat pihak ketiga, CDN, maupun pustaka UI eksternal.
5. **Kode sumber bersih dan mudah dibaca:** Setiap modul compiler, runtime, dan *output* Assembly v0 dirancang agar mudah diinspeksi dan di-*debug* manusia.

---

## 2. Arsitektur Kompilasi Multi-Platform

Kunci agar **Cz-lang** bisa multi-platform adalah **memisahkan frontend dari backend melalui Low-Level Typed IR yang netral terhadap CPU dan OS**.

### 2.1 Pipeline Kompilasi (6 Tahap)

```text
Source (*.cz & *.czi UTF-8)
   |
   v
[1] Lexer                   -> Aliran token + metadata (file, baris, kolom)
   |
   v
[2] Parser                  -> AST logika (*.cz) & AST layout murni (*.czi) di Arena Allocator
   |
   v
[3] Semantic & Desugaring   -> Symbol table, type check, validasi ID kontrol, binding on Form.id.event,
                               lowering UI/defer/interpolasi
   |
   v
[4] Low-Level Typed IR      -> Three-Address Code (buta CPU & OS)
   |
   v
[5] IR Optimizer Ringan     -> Constant folding, dead code elimination, static UI_MARK_DIRTY
   |
   v
[6] Pluggable Emitter       -> Assembly target-spesifik (.asm)
   |
   v
Assembler / Linker          -> Biner native (.exe console/GUI, ELF, Mach-O, .so, .wasm)
```

### 2.2 Mode Kompilasi: CLI, GUI, & Hibrida

Satu *toolchain* `cz.exe` mendukung tiga pola eksekusi seperti fleksibilitas `.bas` dan `.frm` di VB6—tanpa menyeret beban satu sama lain:

| Mode Proyek | Pola Sumber | Subsystem Windows / Link Linux | Perilaku & Beban Binary |
| :--- | :--- | :--- | :--- |
| **CLI Murni** *(gaya `.bas`)* | Hanya `*.cz` dengan `fn main()`, tanpa `use ui` / `*.czi` | PE64 `console` (`/SUBSYSTEM:CONSOLE`); Linux tanpa X11/Wayland | *stdout*/*stderr* aktif; seluruh kode `pal_ui` dan *import* grafis dilewati total |
| **GUI Murni** *(gaya `.frm`)* | Mengimpor `use ui "main.czi"` tanpa `fn main()` | PE64 `GUI` (`/SUBSYSTEM:WINDOWS`); tanpa jendela hitam konsol | Compiler otomatis membangkitkan *entry point* untuk membuat jendela utama & menjalankan *event loop* |
| **Hibrida** *(gaya `Sub Main` -> `Form1.Show`)* | `fn main()` + `use ui "main.czi"` | Otomatis `GUI` (dapat ditimpa lewat `--mode=cli`) | Bebas memproses argumen CLI, mode `--headless`, *single-instance*, lalu memanggil `Main.show()` bila diperlukan |

Override eksplisit selalu tersedia lewat CLI:
- `cz build main.cz --mode=cli` — memaksa *console subsystem* (berguna juga untuk memantau log *debug* aplikasi GUI).
- `cz build main.cz --mode=gui` — memaksa *window subsystem* tanpa jendela konsol.

### 2.3 Strategi Target Platform

| Target | Arsitektur & Format | ABI / Calling Convention | Strategi UI & Device | Prioritas |
| :--- | :--- | :--- | :--- | :--- |
| `win-x64` | x86-64, PE64 (`.exe`) | MS x64 (`RCX, RDX, R8, R9`, shadow space 32B, align 16B) | Win32 + Direct2D/DirectWrite (atau GDI+); COM/HID/WinUSB | Fase 1 (Utama) |
| `linux-x64` | x86-64, ELF64 | SysV AMD64 (`RDI, RSI, RDX, RCX, R8, R9`, red zone 128B) | X11/Wayland + Cairo/OpenGL/Vulkan; `/dev/tty*` & syscall | Fase 5 |
| `linux-arm64` | AArch64, ELF64 | AAPCS64 (`X0-X7`, SP align 16B) | Wayland/EGL; `/dev/tty*`, GPIO, I2C, SPI | Fase 6+ |
| `android-arm64` | AArch64, `.so` (ELF) | AAPCS64 via NDK / NativeActivity atau JNI | Native surface (OpenGL ES/Vulkan) atau wrapper Kotlin | Opsional lanjutan |
| `macos-arm64` | AArch64, Mach-O | ARM64 Apple + kewajiban code signing | Cocoa/AppKit + Metal; IOKit | Opsional lanjutan |
| `wasm32` | WebAssembly (`.wat`/`.wasm`) | Stack machine + impor JS | Canvas 2D / WebGL / DOM binding | Opsional lanjutan |

### 2.4 Jalur Assembler & Linker

| Jalur | Alat | Kelebihan | Kekurangan | Penggunaan |
| :--- | :--- | :--- | :--- | :--- |
| NASM + Linker *(Default)* | `nasm` + `lld-link` / `lld` | Satu sintaks Intel untuk `win64`, `elf64`, dan `macho64`; mudah di-*debug* | Perlu tahap *linking* terpisah | Standar multi-platform |
| FASM *(Opsi Windows)* | 1 file `fasm.exe` | Langsung menghasilkan PE64 `.exe` (`console` maupun `GUI`) beserta Import Table tanpa linker | Dialek khusus & fokus x86/x64 | Mode cepat Windows x64 |
| Direct PE64 Emitter | Tanpa alat eksternal | 100% *standalone* dalam satu biner `cz.exe` | Harus menulis encoding opcode x86-64 & header PE sendiri | Tahap lanjut pasca v1.0 |

---

## 3. Desain Bahasa & Sistem Tipe

### 3.1 Tipe Data Primitif (Ukuran Eksplisit Lintas OS)

Hindari tipe ambigu seperti `int` atau `long` karena ukurannya berbeda antara Windows (LLP64) dan Linux (LP64).

- **Integer bertanda:** `i8`, `i16`, `i32`, `i64`, `isize`
- **Integer tak bertanda:** `u8`, `u16`, `u32`, `u64`, `usize`
- **Floating-point:** `f32`, `f64`
- **Logika & Teks:** `bool`, `str` (slice UTF-8 `{ ptr: *u8, len: usize }`)
- **Memori & Koleksi:** `ptr` (pointer tak bertipe), `*T` (pointer bertipe), `[]T` (slice `{ ptr, len }`), `[N]T` (array statis)
- **Kosong:** `void`

### 3.2 Tipe Komposit & Error Handling

- `struct`: Tata letak teratur sesuai *alignment* target.
- `packed struct`: Presisi byte/bit tanpa *padding* tersembunyi untuk protokol serial, USB, header file biner, dan register perangkat.
- `enum`: *Tagged union* yang dapat membawa data per varian.
- `?T` (`Option<T>`): *Null-safety* eksplisit.
- `Result<T, E>`: Pengembalian `Ok(nilai)` atau `Err(kesalahan)` tanpa *exception* tersembunyi.
- `match`: Pencocokan pola menyeluruh (*exhaustive*) yang divalidasi pada waktu kompilasi.

### 3.3 Model Memori (Tanpa Garbage Collector)

1. **Stack frame:** Variabel lokal default dengan ukuran tetap.
2. **Scoped Arena:** Alokasi cepat (*bump pointer*) untuk string sementara, parsing, dan satu bingkai layout UI; seluruh arena direset sekaligus saat *scope* berakhir.
3. **Heap eksplisit:** Melalui alokator standar (`pal_sys`) untuk data yang hidup lintas fungsi.
4. **`defer`:** Menjamin eksekusi kode pembersihan (seperti `CloseHandle` / menutup *socket*) tepat sebelum fungsi kembali di semua jalur keluar.

### 3.4 FFI, Device & Kompilasi Bersyarat

- Deklarasi library eksternal satu baris gaya VB6: `extern "kernel32.dll" fn ReadFile(...) -> bool`
- Blok assembly sebaris untuk operasi tingkat perangkat keras: `asm { ... }`
- Seleksi target statis saat kompilasi: `#if target.os == "windows" ... #elif target.os == "linux" ... #endif`

### 3.5 Desain Lapisan Visual Deklaratif (`*.czi`, Design-First ala VB6)

- **Pemisahan layout & logika:** File `*.czi` hanya memuat deklarasi `window`, `component`, container (`column`, `row`), dan kontrol (`label`, `button`, dll.) beserta properti visualnya.
- **Event opsional (*no-op* default):** Kontrol di `*.czi` boleh dikompilasi dan dijalankan tanpa satu baris aksi pun—efek *hover*/tekan tetap berjalan di `pal_ui`, dan *compiler* tidak menghasilkan *stub* handler kosong di Assembly (opsional menampilkan peringatan `warn[CZ104]` pada mode rilis).
- **Binding terpisah di `*.cz`:** Hubungkan logika dari file `*.cz` menggunakan `use ui "main.czi"` dan blok `on Window.id.event { ... }`.
- **Mutasi langsung & reaktivitas statis:** Baik mutasi langsung properti kontrol (`Main.lblStatus.text = "Siap"`) maupun variabel `state` di-*lower* ke mekanisme IR yang sama (`UI_MARK_DIRTY`), sehingga `pal_ui` hanya menggambar ulang area yang berubah tanpa *Virtual DOM*.
- **Siap *Visual Form Designer* dua arah:** Karena bebas logika imperatif, `*.czi` dapat disimpan ulang oleh *Form Designer* (drag-and-drop) tanpa menyentuh atau merusak file `*.cz`.

### 3.6 Daftar Keyword Awal v0.1

```text
fn, extern, return, let, var, const, struct, packed, enum,
if, else, match, while, for, in, break, continue, defer,
true, false, null, as, sizeof, asm,
use, ui, window, component, state, on
```

### 3.7 Contoh Pemisahan File (`main.czi` + `main.cz`)

**File `main.czi` (Layout murni — valid dijalankan meski belum ada aksi di `main.cz`):**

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

**File `sensor.cz` (Modul device & `packed struct`):**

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

**File `main.cz` (Binding event terpisah — dapat diisi bertahap):**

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

## 4. Arsitektur Runtime, PAL & Standard Library

### 4.1 Runtime Inti (Minimalis, Tanpa CRT Gemuk)

- `arena`: *Bump allocator* untuk kebutuhan runtime/UI.
- `str`: Operasi slice UTF-8 (`len`, `slice`, `eq`, interpolasi).
- `panic`: Penanganan kesalahan fatal dan kode keluar proses.
- Tidak ada *background garbage collector* atau *thread* tersembunyi.

### 4.2 Platform Abstraction Layer (`pal/`)

| Modul | Tanggung Jawab | Implementasi Windows (`pal/win/`) | Implementasi Linux (`pal/linux/`) |
| :--- | :--- | :--- | :--- |
| `pal_sys` | Alokasi memori, CLI args, clock monotonik, exit | `VirtualAlloc`, `GetCommandLineW`, `QueryPerformanceCounter`, `ExitProcess` | `mmap`, `argv`/`envp`, `clock_gettime`, `syscall exit` |
| `pal_io` | File, konsol, pipe, socket | `CreateFileW`, `ReadFile`, `WriteFile`, Winsock2 | `open`, `read`, `write`, POSIX sockets |
| `pal_device` | Serial/COM, HID, USB | Win32 COM port, SetupAPI/WinUSB/HID | `/dev/tty*`, `termios`, `ioctl`, `libusb`/hidraw |
| `pal_ui` | Window, event loop, input, kanvas 2D | Win32 + Direct2D/DirectWrite (atau GDI+) | X11/Wayland + Cairo/OpenGL/Vulkan |

### 4.3 Standard Library (`std/*.cz`)

Sebisa mungkin ditulis menggunakan **Cz-lang** sendiri di atas kontrak `pal/`:
- `std/mem.cz`: Utilisasi *arena*, salin/set buffer byte.
- `std/sys.cz`: Argumen proses, environment, waktu, exit.
- `std/fs.cz`: Baca/tulis file & direktori.
- `std/device.cz`: Framing serial, pembacaan `packed struct`, *endianness helpers*.
- `std/ui.cz`: Definisi *widget*, *layout box model* (flex/column/row), tema gelap, serta *event dispatch*.

---

## 5. Aturan Kritis ABI & Konvensi Platform

### 5.1 Windows x64 (MS x64 ABI)
- 4 argumen integer/pointer pertama: `RCX`, `RDX`, `R8`, `R9` (argumen ke-5 dst lewat stack).
- Wajib menyediakan **shadow space 32 byte** sebelum instruksi `call`.
- Register `RSP` wajib berkelipatan **16 byte** tepat sebelum `call`.
- Nilai kembalian berada di `RAX`.
- Tanpa CRT, titik masuk (*entry point*) harus berakhir dengan panggilan `ExitProcess`, **bukan** instruksi `ret`.

### 5.2 Linux x64 (SysV AMD64 ABI)
- 6 argumen integer/pointer pertama: `RDI`, `RSI`, `RDX`, `RCX`, `R8`, `R9`.
- Terdapat *red zone* 128 byte di bawah `RSP`.
- `RSP` tetap berkelipatan 16 byte sebelum `call`.

### 5.3 ARM64 (AAPCS64)
- 8 argumen pertama: `X0` hingga `X7`.
- Stack pointer `SP` wajib selalu berkelipatan 16 byte.

### 5.4 Aturan String Lintas OS
- Seluruh teks internal di dalam compiler `cz`, IR, dan `std/*.cz` wajib **UTF-8**.
- Konversi UTF-8 ke UTF-16 (*wide char*) hanya boleh dilakukan di dalam `pal/win/` tepat saat memanggil fungsi Win32 berakhiran `W`.

---

## 6. Spesifikasi Awal Low-Level Typed IR (Three-Address Code)

Instruksi IR sengaja dibuat seragam dan bebas nama register fisik:

- **Alokasi & Memori:** `ALLOC_STACK`, `LOAD`, `STORE`, `FIELD_PTR`, `INDEX_PTR`, `CAST`, `SIZEOF`
- **Konstanta & Aritmatika:** `CONST_INT`, `CONST_FLOAT`, `CONST_STR`, `ADD`, `SUB`, `MUL`, `DIV`, `MOD`, `NEG`
- **Bitwise & Perbandingan:** `AND`, `OR`, `XOR`, `SHL`, `SHR`, `CMP_EQ`, `CMP_NE`, `CMP_LT`, `CMP_LE`, `CMP_GT`, `CMP_GE`
- **Alur Kontrol:** `LABEL`, `JMP`, `JMP_IF`, `JMP_UNLESS`, `RET`
- **Pemanggilan:** `CALL`, `EXTERN_CALL` (menyimpan nama simbol & library untuk Import Table)
- **Metadata UI (Pra-Lowering):** `UI_MARK_DIRTY(widget_or_state_id)` yang disisipkan otomatis setelah mutasi properti kontrol atau `state` terikat.

Pada v0.1, emitter cukup menerjemahkan tiap nilai virtual IR ke slot stack `[rbp - offset]` dan mengevaluasinya lewat akumulator `RAX`. Optimasi alokasi register (*linear scan register allocation*) ditunda hingga Fase 6.

---

## 7. Struktur Direktori Proyek (`cz-lang/`, Bootstrap C11/C17)

```text
cz-lang/
  rencana_blueprint_cz_lang.md
  docs/
    SPEC_v0.1.md            # Spesifikasi formal Fase 0 (keyword, presedensi, EBNF, CZxxx, ADR)
  src/
    main.c                  # CLI cz.exe: build, run, emit-asm, test, --target, --mode, --out, --opt
    common/
      arena.c / arena.h     # Bump allocator (AST, IR, string interning)
      str.c / str.h         # Slice UTF-8 & StringBuilder
      diag.c / diag.h       # Pelapor error format CZxxx dengan cuplikan baris & kolom
    frontend/
      lexer.c / lexer.h     # Tokenizer UTF-8 (dipakai bersama oleh *.cz & *.czi)
      ast.h                 # Definisi node AST (logika *.cz & layout murni *.czi)
      parser.c / parser.h   # Recursive descent + Pratt expression parser
      czi_parser.c          # Parser khusus deklarasi visual murni *.czi (ramah Designer)
      sema.c / sema.h       # Symbol table, type checker, binding on Form.id.event, & desugaring
    ir/
      ir.h                  # Definisi opcode Three-Address Code
      ir_gen.c              # Lowering AST -> IR + static UI dirty tracking
      ir_opt.c              # Constant folding & dead code elimination
    backend/
      backend.h             # Kontrak interface seragam seluruh emitter
      emit_x64_win.c        # Emitter Assembly x86-64 (MS x64 ABI, PE64 console/GUI)
      emit_x64_linux.c      # Emitter Assembly x86-64 (SysV ABI, ELF64)
      emit_arm64.c          # Emitter AArch64 (Tahap lanjut)
    driver/
      build.c               # Orkestrasi deteksi mode CLI/GUI/hibrida, nasm/fasm & linker
  std/
    mem.cz
    sys.cz
    fs.cz
    device.cz
    ui.cz
  pal/
    win/                    # Win32, Direct2D/GDI+, COM port, konversi UTF-16
    linux/                  # Syscall, termios, X11/Wayland
  tests/
    golden/                 # Pasangan file *.cz / *.czi + output ekspektasi
  examples/
    hello.cz                # Mode CLI murni
    serial_reader.cz        # Akses device / packed struct
    ui_counter/
      main.czi              # Layout murni (bisa dijalankan tanpa aksi)
      main.cz               # Binding event terpisah
```

---

## 8. Peta Jalan Eksekusi (Build Plan Bertahap)

| Fase | Versi | Fokus Utama | Kriteria Lulus (Definition of Done) |
| :--- | :--- | :--- | :--- |
| Fase 0 | Spec | Spesifikasi **Cz-lang** (`*.cz` & `*.czi`) dan EBNF v0.1 | Dokumen grammar final; daftar keyword & kode `CZxxx` bebas konflik |
| Fase 1 | v0.1 | Vertical slice `cz.exe` Windows x64 (CLI murni) | File `*.cz` (fungsi, `i64`, `bool`, `str`, `if`/`while`, `extern`) menjadi `.exe` konsol tanpa CRT |
| Fase 2 | v0.2 | Inti bahasa lengkap | `struct`, `packed struct`, `enum`, `match`, `Result`/`Option`, pointer/slice, `defer`, `for`, interpolasi, `#if target.os` lolos golden tests |
| Fase 3 | v0.3 | Akses device & std dasar | Blok `asm`, `std/mem.cz`, `std/fs.cz`, `std/device.cz`; berhasil membuat utilitas nyata pembaca biner/COM port |
| Fase 4 | v0.4 | Mesin visual deklaratif (`*.czi`, design-first) | `czi_parser.c`, *event* opsional (*no-op*), binding `on Form.id.event`, mode GUI & hibrida menghasilkan `.exe` native ramping |
| Fase 5 | v0.5 | Multi-platform pertama | `cz build --target=linux-x64` melakukan *cross-compile* dari Windows ke ELF64 & berjalan di Linux/WSL |
| Fase 6 | v1.0 | Self-hosting & optimasi | Compiler ditulis ulang dalam `*.cz`; *double-bootstrap* menghasilkan biner identik bit-for-bit + *linear scan register allocation* |

### Checklist Operasional per Fase

#### Fase 0 — Spesifikasi Inti
- [x] Tetapkan nama resmi bahasa (**Cz-lang**), disiplin 2 ekstensi (`*.cz` dan `*.czi`), dan CLI (`cz.exe`).
- [x] Tetapkan konsep *design-first* ala VB6 (*event* opsional, binding terpisah) dan mode CLI/GUI/hibrida.
- [x] Kunci daftar keyword v0.1, kode diagnostik `CZxxx`, dan tabel presedensi operator. (lihat `docs/SPEC_v0.1.md`)
- [x] Tulis grammar formal EBNF ringkas untuk `*.cz` dan `*.czi`. (lihat `docs/SPEC_v0.1.md`)
- [x] Bekukan contoh referensi (`hello.cz`, `serial_reader.cz`, `ui_counter/main.czi` + `main.cz`).

#### Fase 1 — Vertical Slice (v0.1, Windows x64)
- [x] Implementasi `arena`, `str`, dan `diag` (format `error[CZxxx]`) di C11/C17 murni.
- [x] Implementasi `lexer` UTF-8 lengkap dengan baris/kolom.
- [x] Implementasi `parser` (*recursive descent* + *Pratt parser*).
- [x] Implementasi `sema` dasar (fungsi, variabel lokal, tipe `i64`/`bool`/`str`/`ptr`).
- [x] Implementasi `ir_gen` dasar dan `emit_x64_win.c` (MS x64 ABI, PE64 console, `ExitProcess`).
- [x] Integrasi `driver/build.c` dengan NASM+linker (dan opsi lokal `--asm=ml64` + `link.exe` MSVC).
- [x] Verifikasi `examples/hello.cz` memanggil `WriteFile` & `ExitProcess` langsung.

#### Fase 2 — Kelengkapan Inti Bahasa (v0.2)
- [x] Dukungan semua tipe integer/float eksplisit dan *cast* `as`.
- [x] Dukungan `struct`, `packed struct`, `sizeof`, pointer `*T`, dan slice `[]T`.
- [x] Dukungan `enum`, `Option<T>`, `Result<T, E>`, dan `match` menyeluruh.
- [x] Dukungan `defer`, loop `for`, dan interpolasi string.
- [x] Dukungan `#if target.os` / `#elif` / `#endif`.
- [x] Tambah `ir_opt.c` (*constant folding* & *dead code elimination*).
- [x] Siapkan suite `tests/golden/` otomatis (`cz test`).

#### Fase 3 — Device & Standard Library Awal (v0.3)
- [x] Dukungan blok `asm { ... }` di parser, IR, dan emitter.
- [x] Tulis `pal/win/` untuk `sys`, `io`, dan `device` (UTF-16 `CreateFileW`, `VirtualAlloc`, `QueryPerformanceCounter`, `serial_reader.cz`).
- [x] Tulis `std/mem.cz`, `std/sys.cz`, `std/fs.cz`, dan `std/device.cz`.
- [x] Bangun & uji `examples/serial_reader.cz` atau parser file biner nyata.

#### Fase 4 — Mesin UI Deklaratif Native (`*.czi`, v0.4)
- [x] Implementasi `frontend/czi_parser.c` (layout murni bebas logika imperatif, mendukung blok `window` & `component`).
- [x] Dukungan mode kompilasi otomatis (`CLI` / `GUI` / `hibrida`) dan *flag* `--mode=cli|gui` di `driver/build.c`.
- [x] Tulis `pal/win/ui` berbasis Win32 native zero-CRT (`pal/win/cz_ui_win.c`).
- [x] Implementasi *event* opsional (*no-op* default, *jump table* hanya untuk *handler* yang aktif, opsional `warn[CZ104]`).
- [x] Implementasi *binding* `on Window.id.event`, mutasi properti kontrol (`Main.lblStatus.text = ...`), dan `UI_MARK_DIRTY`.
- [x] Uji `examples/ui_counter/main.czi` dijalankan sendirian tanpa aksi, lalu dihubungkan dengan `main.cz`.

#### Fase 5 — Bukti Multi-Platform (v0.5)
- [x] Implementasi `backend/emit_x64_linux.c` (SysV ABI, format ELF64, syscall `SYS_exit(60)` zero-CRT).
- [x] Implementasi `pal/linux/` (`cz_sys_linux.S` syscall shim, `#elif target.os == "linux"` di `std/sys.cz`).
- [x] Uji *cross-compile* dari Windows menggunakan `cz build --target=linux-x64`.
- [x] Jalankan seluruh `tests/golden/` CLI & `linux_suite.elf` di Linux / WSL Ubuntu.

#### Fase 6 — Self-Hosting & Optimasi (v1.0)
- [x] Tambah *linear scan register allocation* pada tahap backend (`src/backend/regalloc.c`, callee-saved `rbx`/`r12`–`r15` di Win64 & Linux x64, trafik stack `196 -> 40`).
- [x] Perbaiki *use-after-free* cuplikan baris `diag.c` (`line_text` disalin ke `DiagList.arena`) & tambah *auto-deref* `p.field` untuk `*Struct` di `sema.c` + `ir_gen.c`.
- [x] Tulis ulang *lexer*, *parser*, `czi_parser`, *sema*, *IR*, dan *emitter* menggunakan `*.cz` *(seluruh pipeline modular aktif di `compiler/`: `cz_tokens.cz`, `cz_ast.cz`, `cz_parser.cz`, `cz_czi_parser.cz`, `cz_sema.cz`, `cz_ir.cz`, `cz_emit_x64.cz`, `czc_v1.cz` -> **133.120 B** zero-CRT PE64; mengompilasi `struct`+`*Struct`+`const`+`extern` 5-arg+`str`+`fib`+loop menjadi `v1_out.exe` **4.096 B** cetak `SELF_IR_OK`, exit `42`)*.
- [x] Kompilasi compiler v1 menggunakan v0 -> `stage1` (`build/bootstrap/stage1.exe`, **117.248 B** dari `compiler/cz_bootstrap.cz`).
- [x] Kompilasi compiler v1 menggunakan `stage1` -> `stage2` (`build/bootstrap/stage2.exe`, **186.880 B**, `BOOT_OK:fn=94,ir=10596,fold=13`).
- [x] Kompilasi compiler v1 menggunakan `stage2` -> `stage3` (`build/bootstrap/stage3.exe`, **186.880 B**).
- [x] Verifikasi hash biner `stage2 == stage3` (*reproducible bootstrap*, `link /BREPRO`):
  - `SHA256(stage2.asm) == SHA256(stage3.asm)` = `2795C19847778769FAD3BD0028655C79EEA6AE0DC64D60B3065B86DE2BF9FE9F`
  - `SHA256(stage2.exe) == SHA256(stage3.exe)` = `9B8FF91B7D47CB40E1923F2F1B8582A8C9A255A9B71940D35B7ECDD8DB747F85`
- [x] Mulai `backend/emit_arm64.c` setelah v1.0 stabil (`src/backend/emit_arm64.c`, `pal/linux/cz_sys_arm64.S`, target `linux-arm64` AAPCS64 zero-libc -> `arm64_suite.elf` **9.184 B** `EM_AARCH64`, terverifikasi **live** di `qemu-aarch64` WSL: `ARM64_OK:arch=64,sum=55,pkt=300` exit `0`, `02_const_fold` exit `42`).

---

## 9. Strategi Pengujian & Verifikasi

- **Golden Tests (`tests/golden/`):** Setiap fitur baru wajib memiliki minimal 1 kasus sukses (bandingkan *stdout* & *exit code*) dan 1 kasus gagal kompilasi (verifikasi kode `CZxxx`, baris, dan kolom).
- **Validasi Mode Subsystem:** Pastikan kompilasi mode CLI tidak menyertakan simbol/import `pal_ui`, sementara mode GUI berjalan tanpa memunculkan jendela konsol.
- **Validasi `*.czi` Standalone:** Uji file `*.czi` tanpa *handler* di `*.cz` selalu lulus kompilasi dan tidak membangkitkan *stub* fungsi kosong di Assembly.
- **Validasi ABI Otomatis:** Uji pemanggilan fungsi dengan 1, 4, 5, dan 8 parameter untuk memastikan *shadow space* dan perataan *stack* 16 byte tidak meleset.
- **Validasi `packed struct`:** Bandingkan `sizeof` dan *offset* tiap field terhadap representasi byte protokol nyata.
- **Inspeksi Assembly (`cz emit-asm`):** Wajib tersedia sejak Fase 1 agar setiap hasil generasi kode dapat diaudit secara manual.

---

## 10. Aturan Disiplin & Mitigasi Risiko

1. **Kunci register & ABI di `backend/`:** Frontend dan IR tidak boleh mengenal nama register (`RCX`, `RDI`, `X0`) atau ukuran *shadow space*.
2. **Disiplin dua ekstensi:** Jaga ekosistem hanya pada `*.cz` (logika) dan `*.czi` (antarmuka visual); jangan menambah ekstensi kode ketiga.
3. **Jangan bangun UI sebelum FFI & `packed struct` matang:** Lapisan visual berdiri langsung di atas pemanggilan API OS dan struktur data yang akurat.
4. **Kendalikan *feature creep*:** Tunda *generics* penuh, *async/await*, *reflection*, dan *package manager* hingga pasca v1.0.
5. **Gunakan satu target OS hingga v0.4:** Hindari menulis emitter Linux atau ARM64 sebelum arsitektur frontend dan IR teruji penuh di Windows x64.
6. **Jaga kebersihan kode & dokumentasi:** Semua kode ditulis penuh dan mudah dibaca tanpa *minification* maupun jalan pintas *macro* yang membingungkan.