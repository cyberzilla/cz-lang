# Cz-lang Benchmarks (`v7.8.0` Baseline → Phase 1 Quick Wins)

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

## Windows x64 (`--target=win-x64`, post Phase 1a quick wins)

Changes applied: zero-repeat array elision (`0`, `0.0`, `false`) + counted loop for non-zero repeats (`> 16`), `STMT_LET` copy elision for zero-init arrays, `rep stosq` / `rep movsq` for `> 64 B` zero/copy (`direct_buf.c`, plus ARM64/WASM32 loops), scaled `lea` for `IR_INDEX_PTR`, `imm32` ALU/shift/cmp folding, direct `mov rcx, reg`, and regalloc profitability filtering (`!in_loop && refs <= 2` skip callee-saved push/pop).

| Workload | `--opt=0` Compile | `--opt=0` Size | `--opt=0` Run (med) | `--opt=1` Compile | `--opt=1` Size | `--opt=1` Run (med) | Vlang `-prod` |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | :--- |
| `01_fib_loops` (`fib(35)` + 10M loop) | 26.0 ms | 9,216 B | 131.00 ms | 22.8 ms | 9,216 B | 131.03 ms | pending (`v` absent) |
| `02_matrix_mul_f64` (`64x64` × 20) | 20.6 ms | 10,752 B | 43.00 ms | 21.2 ms | **10,240 B** *(was 809 KB)* | **30.84 ms** *(−28% vs opt=0)* | pending (`v` absent) |
| `03_json_parse` (50k `std.json` lookups) | 18.6 ms | 22,016 B | 132.48 ms | 19.1 ms | 16,384 B | 144.69 ms | pending (`v` absent) |
| `04_sha256_hash` (2000 × 4 KB = 8 MB) | 26.3 ms | 198,144 B | 438.23 ms | 23.7 ms | **21,504 B** *(was 33 KB)* | **393.30 ms** *(−10% vs opt=0)* | pending (`v` absent) |
| `05_byte_scan` (1000 × 64 KB = 64 MB) | 18.3 ms | 10,240 B | 356.88 ms | 20.4 ms | **9,728 B** *(was 182 KB)* | **335.63 ms** *(−6% vs opt=0)* | pending (`v` absent) |

> **Note:** Earlier `v7.8.0` baseline timings on Windows x64 (`232–678 ms`) had no warmup run and included cold Windows Defender scanning (~100–210 ms on freshly emitted binaries). Linux x64 comparisons below are directly apples-to-apples (no AV scan).

## Linux x64 (`--target=linux-x64 --opt=1`, WSL2)

| Workload | Baseline Size | After Size | Baseline Run | After Run | Speedup |
| :--- | ---: | ---: | ---: | ---: | ---: |
| `01_fib_loops` | 12,288 B | 12,288 B | 133.66 ms | 132.65 ms | 1.01× |
| `02_matrix_mul_f64` | 811,008 B | **12,288 B** *(−98.5%)* | 58.77 ms | **30.37 ms** | **1.94×** |
| `03_json_parse` | 20,480 B | 20,480 B | 147.67 ms | **131.08 ms** | **1.13×** |
| `04_sha256_hash` | 36,864 B | **24,576 B** *(−33.3%)* | 558.22 ms | **462.26 ms** | **1.21×** |
| `05_byte_scan` | 184,320 B | **12,288 B** *(−93.3%)* | 422.06 ms | **297.13 ms** | **1.42×** |

## WebAssembly (`--target=wasm32 --opt=1`, Node.js)

| Workload | Compile Time | `.wasm` Size | Run (med) |
| :--- | ---: | ---: | ---: |
| `06_wasm_compute` (`fib(32)` + 2M loop) | 16.9 ms | **494 B** | 15.68 ms *(was 17.16 ms)* |

## Next Optimization Targets (Phase 1b `v8.0.0`)

1. **Full GPR + XMM register allocation** (currently only 5 callee-saved integer GPRs; `f64` values bounce through stack on every op in `02_matrix_mul_f64` and `01_fib_loops` still spills `n`/args on every recursive call).
2. **SSA IR (`Mem2Reg`, `SCCP`, `GVN/CSE`, `LICM`, inlining & tail-call optimization)** to close the remaining gap against `gcc -O2/-O3` (`v -prod`) on `01_fib_loops`, `04_sha256_hash`, and `05_byte_scan`.
