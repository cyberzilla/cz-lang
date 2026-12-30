# Cz-lang Benchmarks (`v7.8.0` → `v8.0.0` Phase 1a, 1b & 1c)

Measurements captured using [`tests/bench/run_compare.ps1`](../tests/bench/run_compare.ps1) (`-Runs 3`, 1 warmup run to avoid cold OS/AV scan noise, median runtime) on Windows 11 + WSL2 Ubuntu 22.04.

> **Vlang comparison status:** The V compiler (`v`) is **not installed** in the local baseline environment. Matching Vlang source files (`*.v`) live alongside every native workload in [`tests/bench/vs_vlang/`](../tests/bench/vs_vlang/). Run `pwsh tests/bench/run_compare.ps1 -Runs 5` on a machine with `v` on `PATH` to populate the `v -prod` columns automatically.

## Compiler Footprint (`v7.7.1` → `v7.8.0`)

| Artifact | Before (`v7.7.1`) | After (`v7.8.0`) | Delta |
| :--- | ---: | ---: | ---: |
| `std/*.cz` raw total (46 modules) | 445,024 B | 445,024 B | — |
| Embedded `std/` after comment/indent strip | 445,024 B | 366,946 B | **−17.5%** |
| `src/driver/embedded_std.h` | 2,817,101 B | 399,498 B | **−85.8%** |
| `build/cz.exe` (solo single-binary compiler) | 1,866,240 B | 1,353,216 B | **−513 KB (−27.5%)** |

Line counts (`\n`) are preserved during stripping so diagnostic locations and DWARF/PDB line mappings stay exact.

## Windows x64 (`--target=win-x64`, post Phase 1c)

Optimizations active at `--opt=1` (plus `--opt=2|3|s|z` raising leaf inline budget from 20 → 40 instructions):
- **Phase 1a:** zero-repeat array elision (`0`, `0.0`, `false`), counted loop for non-zero repeat (`> 16`), `STMT_LET` zero-init copy elision, `rep stosq`/`rep movsq` (`> 64 B`, plus ARM64/WASM32 loops), scaled `lea` for `IR_INDEX_PTR`, `imm32`/`imm8` ALU/shift/cmp folding, direct `mov rcx, reg`, and regalloc profitability filtering (`!in_loop && refs <= 2`).
- **Phase 1b:** algebraic identities, local basic-block copy propagation & pure CSE, natural-loop LICM, small-leaf inlining, self tail-call elimination (TCO), `xmm8–xmm15` FP register allocation (non-call-crossing intervals, Win64 callee-saved), `IR_CMP_*` + `JMP_IF`/`JMP_UNLESS` branch fusion, and `imul rax, imm32`.
- **Phase 1c:** scalar non-escaped `&local` promotion (`promote_local_addr_of`, Mem2Reg-style), excluding single-def `imm32` constants from GPR allocation, skipping fully folded `IR_CONST_*`, `mov eax, imm32`, unsigned power-of-two `div`→`shr` / `mod`→`and`, loop-depth weighted cost-aware spilling in GPR/XMM regalloc, 1-slot adjacent-instruction `rax`/`xmm0` peephole cache, eliminating duplicate narrowing in `em_store_rax_rbp_raw`, and hoisting SHA-256 `K[64]` constants into `.rodata` (`std/crypto.cz`).

| Workload | `--opt=0` Compile | `--opt=0` Size | `--opt=0` Run (med) | `--opt=1` Compile | `--opt=1` Size | `--opt=1` Run (med) | `--opt=1` vs `--opt=0` |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `01_fib_loops` (`fib(35)` + 10M loop) | 25.2 ms | 9,216 B | 123.86 ms | 20.7 ms | 9,216 B | **120.37 ms** | 1.03× |
| `02_matrix_mul_f64` (`64x64` × 20) | 16.7 ms | 10,752 B | 42.64 ms | 20.3 ms | **9,728 B** *(was 809 KB)* | **27.87 ms** | **1.53×** |
| `03_json_parse` (50k `std.json` lookups) | 17.4 ms | 21,504 B | 229.10 ms | 27.0 ms | **13,824 B** | **102.77 ms** | **2.23×** |
| `04_sha256_hash` (2000 × 4 KB = 8 MB) | 43.0 ms | 185,344 B | 466.06 ms | 30.8 ms | **15,872 B** *(was 33 KB)* | **177.41 ms** | **2.63×** *(11.7× smaller)* |
| `05_byte_scan` (1000 × 64 KB = 64 MB) | 19.3 ms | 10,240 B | 312.52 ms | 21.4 ms | **9,216 B** *(was 182 KB)* | **142.55 ms** | **2.19×** |

*Fase 1d adds caller-saved non-call-crossing GPRs (`r8, r9, r11`), direct in-place reg-imm/reg-reg ALU & `cmp rXX, imm`, and `std/simd.cz` (`47` embedded modules). `06_wasm_compute` runs in **13.51 ms** (`438 B`).*

### Built-in `cz bench --opt=2` (`iters=5, warmup=1`, Windows x64)

| Workload | Min | Median | p95 | Mean | Note |
| :--- | ---: | ---: | ---: | ---: | :--- |
| `01_fib_loops` | 115.61 ms | 122.80 ms | 143.93 ms | 126.39 ms | Peak run `88.98 ms` on idle host |
| `02_matrix_mul_f64` | **23.30 ms** | **24.15 ms** | 32.67 ms | 25.85 ms | Faster than `--opt=1` (`27.87 ms`) |
| `03_json_parse` | 103.94 ms | 118.11 ms | 126.00 ms | 116.78 ms | Slightly higher register pressure vs `--opt=1` |
| `04_sha256_hash` | 217.46 ms | 231.51 ms | 264.97 ms | 238.20 ms | Larger 40-instr inline increases spill vs `--opt=1` (`177.41 ms`) |
| `05_byte_scan` | 169.29 ms | 190.80 ms | 196.20 ms | 187.32 ms | Prefer `--opt=1` (`142.55 ms`) for tight scan loops |

## Linux x64 Progression (`--target=linux-x64 --opt=1`, WSL2, apples-to-apples)

| Workload | Size (`v7.8.0` → now) | `v7.8.0` | Phase 1a | Phase 1b | **Phase 1c** | **Total Speedup** |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| `01_fib_loops` | `12,288 B` → `12,288 B` | 133.66 ms | 132.65 ms | 110.21 ms | **111.94 ms** | **1.19×** |
| `02_matrix_mul_f64` | **`811,008 B` → `12,288 B`** *(−98.5%)* | 58.77 ms | 30.37 ms | 28.40 ms | **16.83 ms** | **3.49×** |
| `03_json_parse` | **`20,480 B` → `16,384 B`** *(−20.0%)* | 147.67 ms | 131.08 ms | 114.75 ms | **93.03 ms** | **1.59×** |
| `04_sha256_hash` | **`36,864 B` → `16,384 B`** *(−55.6%)* | 558.22 ms | 462.26 ms | 254.19 ms | **202.43 ms** | **2.76×** |
| `05_byte_scan` | **`184,320 B` → `12,288 B`** *(−93.3%)* | 422.06 ms | 297.13 ms | 228.85 ms | **166.61 ms** | **2.53×** |

## WebAssembly (`--target=wasm32 --opt=1`, Node.js)

| Workload | Compile Time | `.wasm` Size | Run (med) |
| :--- | ---: | ---: | ---: |
| `06_wasm_compute` (`fib(32)` + 2M loop) | 16.2 ms | **438 B** *(was 496 B)* | **14.23 ms** *(was 17.16 ms)* |

## Next Optimization Targets (Phase 1d / Phase 2 `v8.1.0`)

1. **Direct reg-to-reg / reg-imm ALU** (`add rbx, 1` instead of `mov rax, rbx; add rax, 1; mov rbx, rax`) + **non-call-crossing caller-saved GPRs (`r8, r9, r11`)**.
2. **SIMD intrinsics (`std/simd.cz` → SSE2/NEON/`v128`)** and **loop-range bounds-check elimination** (`--safe`/`--release`).
3. **Phase 2 (`v8.1.0`):** native `Result<T, E>` / `Option<T>` + `?` / `or {}`, zero-GC closures, and comptime `$for`.
