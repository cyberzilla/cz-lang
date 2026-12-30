# Cz-lang Benchmarks (`v7.8.0` → `v8.0.0` Phase 1a & 1b)

Measurements captured using [`tests/bench/run_compare.ps1`](../tests/bench/run_compare.ps1) (`-Runs 3`, 1 warmup run to avoid cold OS/AV scan noise, median runtime) on Windows 11 + WSL2 Ubuntu 22.04.

> **Vlang comparison status:** The V compiler (`v`) is **not installed** in the local baseline environment. Matching Vlang source files (`*.v`) live alongside every native workload in [`tests/bench/vs_vlang/`](../tests/bench/vs_vlang/). Run `pwsh tests/bench/run_compare.ps1 -Runs 5` on a machine with `v` on `PATH` to populate the `v -prod` columns automatically.

## Compiler Footprint (`v7.7.1` → `v7.8.0`)

| Artifact | Before (`v7.7.1`) | After (`v7.8.0`) | Delta |
| :--- | ---: | ---: | ---: |
| `std/*.cz` raw total (46 modules) | 445,024 B | 445,024 B | — |
| Embedded `std/` after comment/indent strip | 445,024 B | 366,589 B | **−17.6%** |
| `src/driver/embedded_std.h` | 2,817,101 B | 398,886 B | **−85.8%** |
| `build/cz.exe` (solo single-binary compiler) | 1,866,240 B | 1,353,216 B | **−513 KB (−27.5%)** |

Line counts (`\n`) are preserved during stripping so diagnostic locations and DWARF/PDB line mappings stay exact.

## Windows x64 (`--target=win-x64`, post Phase 1b)

Optimizations active at `--opt=1` (plus `--opt=2|3|s|z` raising leaf inline budget from 20 → 40 instructions):
- **Phase 1a:** zero-repeat array elision (`0`, `0.0`, `false`), counted loop for non-zero repeat (`> 16`), `STMT_LET` zero-init copy elision, `rep stosq`/`rep movsq` (`> 64 B`, plus ARM64/WASM32 loops), scaled `lea` for `IR_INDEX_PTR`, `imm32`/`imm8` ALU/shift/cmp folding, direct `mov rcx, reg`, and regalloc profitability filtering (`!in_loop && refs <= 2`).
- **Phase 1b:** algebraic identities, local basic-block copy propagation & pure CSE, natural-loop LICM, small-leaf inlining, self tail-call elimination (TCO), `xmm8–xmm15` FP register allocation (non-call-crossing intervals, Win64 callee-saved), `IR_CMP_*` + `JMP_IF`/`JMP_UNLESS` branch fusion, and `imul rax, imm32`.

| Workload | `--opt=0` Compile | `--opt=0` Size | `--opt=0` Run (med) | `--opt=1` Compile | `--opt=1` Size | `--opt=1` Run (med) | `--opt=1` vs `--opt=0` |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `01_fib_loops` (`fib(35)` + 10M loop) | 36.2 ms | 9,216 B | 124.27 ms | 21.2 ms | 9,216 B | **123.12 ms** | 1.01× |
| `02_matrix_mul_f64` (`64x64` × 20) | 20.2 ms | 10,752 B | 42.35 ms | 21.3 ms | **10,240 B** *(was 809 KB)* | **24.89 ms** | **1.70×** |
| `03_json_parse` (50k `std.json` lookups) | 18.8 ms | 22,016 B | 140.30 ms | 18.3 ms | 16,384 B | **100.81 ms** | **1.39×** |
| `04_sha256_hash` (2000 × 4 KB = 8 MB) | 25.9 ms | 198,144 B | 457.40 ms | 30.7 ms | **21,504 B** *(was 33 KB)* | **241.87 ms** | **1.89×** *(9.2× smaller)* |
| `05_byte_scan` (1000 × 64 KB = 64 MB) | 21.7 ms | 10,240 B | 312.65 ms | 19.5 ms | **9,728 B** *(was 182 KB)* | **215.44 ms** | **1.45×** |

## Linux x64 Progression (`--target=linux-x64 --opt=1`, WSL2, apples-to-apples)

| Workload | Size (`v7.8.0` → now) | `v7.8.0` Baseline | Phase 1a | **Phase 1b** | **Total Speedup** |
| :--- | ---: | ---: | ---: | ---: | ---: |
| `01_fib_loops` | `12,288 B` → `12,288 B` | 133.66 ms | 132.65 ms | **110.21 ms** | **1.21×** |
| `02_matrix_mul_f64` | **`811,008 B` → `12,288 B`** *(−98.5%)* | 58.77 ms | 30.37 ms | **28.40 ms** | **2.07×** |
| `03_json_parse` | `20,480 B` → `20,480 B` | 147.67 ms | 131.08 ms | **114.75 ms** | **1.29×** |
| `04_sha256_hash` | **`36,864 B` → `24,576 B`** *(−33.3%)* | 558.22 ms | 462.26 ms | **254.19 ms** | **2.20×** |
| `05_byte_scan` | **`184,320 B` → `12,288 B`** *(−93.3%)* | 422.06 ms | 297.13 ms | **228.85 ms** | **1.84×** |

## WebAssembly (`--target=wasm32 --opt=1`, Node.js)

| Workload | Compile Time | `.wasm` Size | Run (med) |
| :--- | ---: | ---: | ---: |
| `06_wasm_compute` (`fib(32)` + 2M loop) | 17.9 ms | **496 B** | 16.51 ms |

## Next Optimization Targets (Phase 1c `v8.0.0`)

1. **Full SSA/CFG (`Mem2Reg`, `SCCP`, global `GVN`)** + caller-saved GPR register allocation (`r8–r11`, `rsi`, `rdi`) to eliminate remaining `rax`/`rcx` bouncing inside tight loops.
2. **SIMDs (`std/simd.cz` → SSE2/AVX2/NEON/`v128`)** and **loop-range bounds-check elimination** (`--safe`/`--release`).
