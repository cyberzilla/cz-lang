# Arsitektur Internal, Zero-CRT, FFI & WebAssembly

Dokumen ini menjelaskan cara kerja internal **Cz-lang** agar kontributor maupun pengguna tingkat lanjut memahami perilaku memori, performa, pemanggilan OS/C API, dan batasannya.

---

## 1. Alur Pipeline Compiler

```text
*.cz + *.czi + embedded std/*.cz
   │
   ▼
Lexer (src/frontend/lexer.c)
   │
   ▼
Parser & CZI Parser (parser.c, parser_expr.c, czi_parser.c)
   │
   ▼
Lowering v2 (lower_v2.c: generik <T>, trait/impl, async/await, named args)
   │
   ▼
Semantic Analysis (sema.c, sema_expr.c: tipe, exhaustiveness match, warn CZ10x)
   │
   ▼
IR Generation (ir_gen.c)
   │
   ▼
IR Optimizer & Tree-Shaker (ir_opt.c: const folding, DCE, ir_shake_unused)
   │
   ▼
Linear-Scan Register Allocator (regalloc.c: rbx, r12–r15 pada x64)
   │
   ▼
Backend Emitter (--direct zero-tool default / asm opt-in):
  ├─ PE64  (direct_pe64.c + direct_rsrc.c + direct_pdb.c)
  ├─ PE32  (direct_pe32.c + direct_x86.c + direct_rsrc.c)
  ├─ PE64 ARM64 (direct_pe_arm64.c + direct_rsrc.c)
  ├─ ELF64 x64 (direct_elf_x64.c + direct_elf_x64_cairo.c)
  ├─ ELF32 x86 (direct_elf_x86.c + direct_elf_x86_cairo.c)
  ├─ ELF64 ARM64 (direct_elf_arm64.c + direct_elf_arm64_cairo.c)
  └─ Wasm32 (direct_wasm32.c)
```

---

## 2. Disiplin Zero-CRT & Manajemen Memori

- **Tidak ada CRT / libc yang ditautkan wajib** dan **tidak ada garbage collector**.
- Entry point minimal langsung memanggil `fn main()` (atau `cz_ui_run()` untuk aplikasi GUI), lalu keluar melalui OS API:
  - Windows (`win-x64`, `win-x86`, `win-arm64`): `kernel32.dll!ExitProcess`.
  - Linux `x64`: raw syscall `SYS_exit(60)`.
  - Linux `x86`: `int 0x80` `SYS_exit(1)`.
  - Linux `arm64`: raw syscall `SYS_exit(93)`.
- **Pola manajemen memori yang dianjurkan**:
  1. Stack array berukuran tetap (`var buf: [256]u8 = [0; 256]`) untuk pekerjaan singkat.
  2. `std.arena` untuk alokasi berkelompok yang di-reset sekaligus.
  3. `std.vec` / `std.map` / `std.strbuf` / `std.sched` di atas buffer milik caller (zero-malloc).
  4. `sys_alloc()` / `sys_free_sized()` yang dipasangkan dengan `defer` bila butuh alokasi ukuran dinamis.
- **Catatan zero-CRT MSVC**: jika menulis runtime C pendukung (seperti `pal/win/cz_ui_win.c`), hindari buffer stack lokal `> 4 KB` dalam satu fungsi agar MSVC `/Zl /GS-` tidak menyisipkan pemanggilan `__chkstk`.

---

## 3. FFI Native (`extern`) & Inline Assembly

### Windows DLL FFI
Deklarasikan nama DLL dan tanda tangan fungsi persis seperti ABI Win32 (`MS x64` pada `win-x64`, `stdcall` pada `win-x86`):

```cz
#if target.os == "windows"
extern "kernel32.dll" fn Sleep(ms: u32) -> void
extern "user32.dll" fn MessageBoxW(hwnd: ptr, text: *u16, caption: *u16, flags: u32) -> i32
#endif
```

Pada mode `--direct`, compiler membangun tabel impor PE (`IDT`, `ILT`, `IAT`) langsung dari deklarasi `extern` yang benar-benar terjangkau (*tree-shaken*).

### Linux Shared Library & Raw Syscall
```cz
#if target.os == "linux"
extern "linux" fn cz_linux_clock_gettime(clk_id: i32, ts: ptr) -> i32
extern "libsqlite3.so.0" fn sqlite3_open(filename: *u8, db: *ptr) -> i32
#endif
```

Pada jalur ELF dinamis (`src/backend/direct_elf_dyn.c`), library eksternal dimuat lewat `DT_NEEDED`/`dlopen`, sedangkan fungsi `cz_linux_*` dipetakan langsung ke syscall kernel tanpa libc.

### Inline Assembly (`asm`)
Blok `asm` didukung untuk instruksi rendah tertentu (mis. akses register khusus / optimasi target) — selalu bungkus dengan `#if target.arch == "..."` agar tetap portabel.

---

## 4. WebAssembly (`--target=wasm32`)

- Compiler menghasilkan file `.wasm` langsung dari IR tanpa LLVM atau Emscripten.
- Mendukung integer, float `f64`, struct, string, serta impor host `extern "env"` dan `extern "wasi_snapshot_preview1"`:
  ```powershell
  cz build examples/wasm_contract.cz --target=wasm32 --out=build/contract.wasm
  cz build examples/wasm_wasi.cz --target=wasm32 --out=build/wasi_demo.wasm
  ```

---

## 5. Optimasi Compiler (`--opt=1`)

- **Constant folding & dead-code elimination (DCE)** di `src/ir/ir_opt.c`.
- **Whole-program tree-shaking (`ir_shake_unused`)**: memangkas seluruh fungsi, global, string, dan impor `extern` dari modul `std/*.cz` yang tidak terjangkau dari `main` maupun handler UI (`net_diag.exe` ~83 KB → ~22 KB, `sci_calc.exe` ~108 KB → ~79 KB, `hello.exe --no-rsrc` = `2,048 B`).
- **Register allocation (`src/backend/regalloc.c`)**: linear scan Poletto–Sarkar atas 5 register callee-saved (`rbx, r12–r15`) pada `win-x64` dan `linux-x64` (~79,6% pengurangan trafik stack `[rbp - N]`).

---

## 6. Reproducible 3-Stage Self-Hosting Bootstrap

Subset compiler yang ditulis dalam bahasa Cz-lang (`compiler/cz_bootstrap.cz`) membuktikan determinisme *self-hosting* 3 tahap (`stage1` dibangun oleh compiler C → `stage2` dibangun oleh `stage1` → `stage3` dibangun oleh `stage2`):

```powershell
.\tests\verify_bootstrap.ps1
# Verifikasi otomatis: SHA256(stage2.asm) == SHA256(stage3.asm) & SHA256(stage2.exe) == SHA256(stage3.exe)
```

---

## 7. Batasan Platform & Ruang Pengembangan Terbuka

Untuk menjaga keakuratan dokumentasi, berikut batasan yang belum berada dalam cakupan verifikasi lokal `v7.4.0`:

- **`win-arm64`**: validasi mencakup header PE64, IAT, dan `.rsrc`, belum dieksekusi live (belum ada GUI `CZ055`).
- **macOS (`Mach-O`)**: belum didukung.
- **Perangkat fisik**: belum diuji langsung di hardware Windows 7, CPU x86 32-bit asli, perangkat USB/GPIO/I2C/SPI/kamera/printer/biometrik fisik, maupun RPC mainnet Web3 publik.
- **PDB/CodeView**: format biner MSF `7.00` + `RSDS` terverifikasi secara struktural (GUID cocok, `S_PUB32`, `DEBUG_S_LINES`), tetapi belum diuji dibuka langsung di WinDbg / `cdb` / `llvm-pdbutil`.
- **UI inline `--direct` vs runtime penuh**: clipboard `Ctrl+C/V/X` & `WM_MOUSEWHEEL` scrollbar aktif penuh di `pal/win/cz_ui_win.c` dan `cz preview`; jalur inline machine-code `--direct` (`pe64`/`pe32`/Cairo) mendukung `Tab`, `Up`/`Down`, dan `Ctrl+Backspace` clear.
- **Konkurensi**: `std.sched` menyediakan scheduler kooperatif + channel zero-alloc; runtime `async`/multi-thread preemptive penuh belum ada.
