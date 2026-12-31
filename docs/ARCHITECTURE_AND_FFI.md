# Internal Architecture, Zero-CRT, FFI & WebAssembly

This guide explains how **Cz-lang** works under the hood so contributors and advanced users understand memory behavior, optimizations, native OS/C interop, and current platform limits.

---

## 1. Compiler Pipeline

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
Lowering v2 (lower_v2.c: generics <T>, trait/impl, async/await, named args)
   │
   ▼
Semantic Analysis (sema.c, sema_expr.c: types, match exhaustiveness, CZ10x warnings)
   │
   ▼
IR Generation (ir_gen.c)
   │
   ▼
IR Optimizer & Tree-Shaker (ir_opt.c: const folding, DCE, ir_shake_unused)
   │
   ▼
Linear-Scan Register Allocator (regalloc.c: rbx, r12–r15 on x64)
   │
   ▼
Backend Emitter (--direct zero-tool default / asm opt-in):
  ├─ PE64  (direct_pe64.c + direct_rsrc.c + direct_pdb.c)
  ├─ PE32  (direct_pe32.c + direct_x86.c + direct_rsrc.c)
  ├─ PE64 ARM64 (direct_pe_arm64.c + direct_rsrc.c)
  ├─ ELF64 x64 (direct_elf_x64.c + direct_elf_x64_cairo.c + direct_elf_dyn.c)
  ├─ ELF32 x86 (direct_elf_x86.c + direct_elf_x86_cairo.c + direct_elf_dyn.c)
  ├─ ELF64 ARM64 (direct_elf_arm64.c + direct_a64_ui.c + direct_elf_arm64_cairo.c + direct_elf_dyn.c)
  ├─ Shared x64 / UI helpers (direct_buf.c + direct_x64_asm.c + direct_ui_layout.c)
  ├─ Mach-O 64 x64 / ARM64 (direct_macho_x64.c + direct_macho_arm64.c)
  ├─ Shared libraries (.dll/.so/.dylib via direct_shared.c, --mode=dll|so|dylib|shared, --exports=...)
  └─ Wasm32 (direct_wasm32.c + direct_wasm32_bindgen.c)
```

---

## 2. Zero-CRT Discipline & Memory Management

- **No mandatory CRT / libc linkage** and **no garbage collector**.
- Minimal entry points call `fn main()` directly (or `cz_ui_run()` for GUI apps), then terminate through native OS APIs:
  - Windows (`win-x64`, `win-x86`, `win-arm64`): `kernel32.dll!ExitProcess`.
  - Linux `x64`: raw syscall `SYS_exit(60)`.
  - Linux `x86`: `int 0x80` `SYS_exit(1)`.
  - Linux `arm64`: raw syscall `SYS_exit(93)`.
  - macOS (`macos-x64`, `macos-arm64`): raw BSD syscalls (`exit`, `read`, `write`, `open`, `close`, `unlink`, `rename`, `mkdir`, `gettimeofday`, `mmap`, `munmap`, `lseek`, `getdirentries64`).
- **Recommended memory patterns**:
  1. Fixed-size stack arrays (`var buf: [256]u8 = [0; 256]`) for short-lived scratch data.
  2. `std.arena` for grouped allocations reset all at once.
  3. Caller-buffered `std.vec` / `std.map` / `std.strbuf` / `std.sched` (zero-malloc).
  4. `sys_alloc()` / `sys_free_sized()` paired with `defer` when dynamic sizing is required.
- **MSVC zero-CRT note**: when writing supporting C runtime code (such as `pal/win/cz_ui_win.c`), avoid local stack buffers `> 4 KB` inside a single function so MSVC `/Zl /GS-` does not emit unresolved `__chkstk` calls.

---

## 3. Native FFI (`extern`) & Inline Assembly

### Windows DLL FFI
Declare the DLL name and function signature matching the Win32 ABI (`MS x64` on `win-x64`, `stdcall` on `win-x86`):

```cz
#if target.os == "windows"
extern "kernel32.dll" fn Sleep(ms: u32) -> void
extern "user32.dll" fn MessageBoxW(hwnd: ptr, text: *u16, caption: *u16, flags: u32) -> i32
#endif
```

In `--direct` mode, the compiler constructs the PE import tables (`IDT`, `ILT`, `IAT`) directly from reachable (*tree-shaken*) `extern` declarations.

### Linux Shared Libraries & Raw Syscalls
```cz
#if target.os == "linux"
extern "linux" fn cz_linux_clock_gettime(clk_id: i32, ts: ptr) -> i32
extern "libsqlite3.so.0" fn sqlite3_open(filename: *u8, db: *ptr) -> i32
#endif
```

In the dynamic ELF path (`src/backend/direct_elf_dyn.c`), external shared libraries load via `DT_NEEDED`/`dlopen`, while `cz_linux_*` functions map straight to kernel syscalls with no libc.

### Inline Assembly (`asm`)
`asm` blocks support low-level target instructions — always guard them with `#if target.arch == "..."` to stay portable.

---

## 4. WebAssembly (`--target=wasm32`)

- Emits `.wasm` binaries directly from IR without LLVM or Emscripten.
- Supports integers, `f64` floats, structs, strings, `extern "env"` / `extern "wasi_snapshot_preview1"` host imports, and built-in zero-dependency JS/TypeScript binding generation (`--bindgen`, emitting `<out>.js` + `<out>.d.ts` plus `__heap_base`, `__cz_alloc`, and `__cz_heap_reset` with zero Rust, `npm`, or Node.js required):
  ```powershell
  cz build examples/wasm_contract.cz --target=wasm32 --out=build/contract.wasm
  cz build examples/wasm_wasi.cz --target=wasm32 --out=build/wasi_demo.wasm
  cz build examples/wasm_bindgen_demo.cz --target=wasm32 --bindgen --out=build/wasm_bindgen_demo.wasm
  ```

---

## 5. Compiler Optimizations (`--opt=1`)

- **Constant folding & dead-code elimination (DCE)** in `src/ir/ir_opt.c`.
- **Whole-program tree-shaking (`ir_shake_unused`)**: removes unreachable functions, globals, strings, and `extern` imports across all `std/*.cz` modules (`net_diag.exe` ~83 KB → ~22 KB, `sci_calc.exe` ~108 KB → ~79 KB, `hello.exe --no-rsrc` = `2,048 B`).
- **Register allocation (`src/backend/regalloc.c`)**: Poletto–Sarkar linear scan across 5 callee-saved registers (`rbx, r12–r15`) on `win-x64` and `linux-x64` (~79.6% reduction in `[rbp - N]` stack traffic).

---

## 6. Reproducible 3-Stage Self-Hosting Bootstrap

The Cz-lang compiler subset written in Cz-lang itself (`compiler/cz_bootstrap.cz`) proves deterministic 3-stage self-hosting (`stage1` built by the C compiler → `stage2` built by `stage1` → `stage3` built by `stage2`):

```powershell
.\tests\verify_bootstrap.ps1
# Automatically verifies: SHA256(stage2.asm) == SHA256(stage3.asm) & SHA256(stage2.exe) == SHA256(stage3.exe)
```

---

## 7. Native Shared Libraries (`.dll` / `.so` / `.dylib`)

- Supports `--mode=dll|so|dylib|shared` with optional `--exports=sym1,sym2,...` (no `fn main()` required; `cz run` rejects shared libraries).
- **Windows (`PE64`/`PE32`/`PE64 ARM64`)**: emits `IMAGE_FILE_DLL`, sorted export directory (`DataDirectory[0]`) for binary search in `GetProcAddress`, optional PE32 `.reloc`, and companion `.def` file.
- **Linux (`ELF64`/`ELF32`/`ELF64 ARM64`)**: emits `ET_DYN` with `DT_SONAME`, SysV `.hash`, section headers, and `DT_TEXTREL`/`R_386_RELATIVE` on x86.
- **Android (`android-arm64`/`android-x64`)**: emits 16 KB (`0x4000`) page-aligned Bionic `ET_DYN` `.so` (`libc.so`, `liblog.so`, `DT_SONAME`) with zero NDK/Gradle; `scripts/build_apk.ps1` wraps Java/JNI via `javac` + `d8` + `aapt2` + `zipalign -P 16` + `apksigner`. Non-`.so` Android executables emit `PT_INTERP` `/system/bin/linker64`.
- **macOS (`Mach-O 64 x64`/`ARM64`)**: emits `MH_DYLIB` with `LC_ID_DYLIB`, `LC_SYMTAB`/`LC_DYSYMTAB`, and ad-hoc SHA-256 `LC_CODE_SIGNATURE`.
- **Indirect calls (`call_ptr` / `IR_CALL_IND`)**: paired with `fn_addr()`, enables pure-Cz COM vtable servers/clients (`std.com`) and direct `JNIEnv*` slot dispatch (e.g., `NewStringUTF` slot `167`) across `x64`, `ARM64`, and `x86` backends.

---

## 8. Current Platform Limitations & Open Areas

For transparency, the following items are outside local verification scope as of `v8.5.0`:

- **`win-arm64`, `linux-arm64`, `macos-x64`, `macos-arm64`**: executable/dylib headers, exports, and syscalls are structurally validated (and `linux-x64`/`linux-x86` executables plus `win-x64`/`win-x86`/`linux-x64` shared libraries are live-executed via native/WOW64/WSL), while physical ARM64/macOS hardware execution is untested.
- **Android (`android-arm64` / `android-x64`)**: `examples/android_hello/main.cz` packaged via `scripts/build_apk.ps1` (`~136 KB` dual-ABI APK) is **live-verified on a physical ARM64 Android device** (`Hello from Cz-lang ARM64 (zero-NDK)!`, `czAdd(19, 23) = 42`). `android-x64` is verified via `readelf`/`objdump`/`zipalign`/`apksigner` only. Release store packaging (`d8 --release` + custom release keystore) is not yet automated in `scripts/build_apk.ps1`.
- **Conditional compilation (`#if`)**: `#if target.*` / `#elif` / `#else` / `#endif` are supported both at top-level declarations and inside function bodies/blocks.
- **Physical hardware & mainnet endpoints**: not live-tested on physical Windows 7, native 32-bit x86 CPUs, physical USB/GPIO/I2C/SPI/camera/printer/biometric devices, or public Web3 mainnet RPC endpoints.
- **PDB / CodeView**: MSF `7.00` + `RSDS` binary layout is structurally validated (matching GUID, `S_PUB32`, `DEBUG_S_LINES`), but not yet opened directly inside WinDbg / `cdb` / `llvm-pdbutil`.
- **Inline `--direct` UI vs full runtime**: clipboard `Ctrl+C/V/X` & `WM_MOUSEWHEEL` scrollbars are fully active in `pal/win/cz_ui_win.c` and `cz preview`; inline machine-code `--direct` (`pe64`/`pe32`/Cairo) supports `Tab`, `Up`/`Down`, and `Ctrl+Backspace` clear.
- **Concurrency**: `std.sched` provides a zero-allocation cooperative scheduler and ring channel; a full preemptive multi-threaded `async` runtime is not yet implemented.
