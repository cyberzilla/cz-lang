# Cz-lang Benchmarks (`v7.8.0` Baseline)

Baseline measurements captured using [`tests/bench/run_compare.ps1`](../tests/bench/run_compare.ps1) (`-Runs 3`, median runtime) on Windows 11 + WSL2 Ubuntu 22.04.

> **Vlang comparison status:** The V compiler (`v`) is **not installed** in the local baseline environment. Matching Vlang source files (`*.v`) live alongside every native workload in [`tests/bench/vs_vlang/`](../tests/bench/vs_vlang/). Run `pwsh tests/bench/run_compare.ps1 -Runs 5` on a machine with `v` on `PATH` to populate the `v -prod` columns automatically.

## Compiler Footprint (`v7.7.1` -> `v7.8.0`)

| Artifact | Before (`v7.7.1`) | After (`v7.8.0`) | Delta |
| :--- | ---: | ---: | ---: |
| `std/*.cz` raw total (46 modules) | 445,024 B | 445,024 B | — |
| Embedded `std/` after comment/indent strip | 445,024 B | 366,589 B | **−17.6%** |
| `src/driver/embedded_std.h` | 2,817,101 B | 398,886 B | **−85.8%** |
| `build/cz.exe` (solo single-binary compiler) | 1,866,240 B | 1,353,216 B | **−513 KB (−27.5%)** |

Line counts (`\n`) are preserved during stripping so diagnostic locations and DWARF/PDB line mappings stay exact.

## Windows x64 Baseline (`--target=win-x64`)

| Workload | `--opt=0` Compile | `--opt=0` Size | `--opt=0` Run (med) | `--opt=1` Compile | `--opt=1` Size | `--opt=1` Run (med) | Vlang `-prod` |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | :--- |
| `01_fib_loops` (`fib(35)` + 10M loop) | 24.3 ms | 9,216 B | 232.64 ms | 17.6 ms | 9,216 B | 288.12 ms | pending (`v` absent) |
| `02_matrix_mul_f64` (`64x64` x 20) | 27.5 ms | 809,472 B | 72.35 ms | 23.3 ms | 809,472 B | 71.10 ms | pending (`v` absent) |
| `03_json_parse` (50k `std.json` lookups) | 22.1 ms | 22,016 B | 318.83 ms | 20.1 ms | 16,384 B | 279.77 ms | pending (`v` absent) |
| `04_sha256_hash` (2000 x 4 KB = 8 MB) | 28.5 ms | 276,992 B | 620.01 ms | 32.9 ms | 33,280 B | 677.75 ms | pending (`v` absent) |
| `05_byte_scan` (1000 x 64 KB = 64 MB) | 22.9 ms | 182,272 B | 520.34 ms | 26.8 ms | 181,760 B | 514.16 ms | pending (`v` absent) |

## Linux x64 Baseline (`--target=linux-x64 --opt=1`, WSL2)

| Workload | Binary Size | Run (med) |
| :--- | ---: | ---: |
| `01_fib_loops` | 12,288 B | 133.66 ms |
| `02_matrix_mul_f64` | 811,008 B | 58.77 ms |
| `03_json_parse` | 20,480 B | 147.67 ms |
| `04_sha256_hash` | 36,864 B | 558.22 ms |
| `05_byte_scan` | 184,320 B | 422.06 ms |

## WebAssembly Baseline (`--target=wasm32 --opt=1`, Node.js)

| Workload | Compile Time | `.wasm` Size | Run (med) |
| :--- | ---: | ---: | ---: |
| `06_wasm_compute` (`fib(32)` + 2M loop) | 21.3 ms | **494 B** | 17.16 ms |

## Actionable Findings for Phase 1 (`v8.0.0` Optimizer & Regalloc)

1. **Array repeat-initializer bloat:** `[0.0; 4096]` (`02_matrix_mul_f64` -> **809 KB**) and `[0; 65536]` (`05_byte_scan` -> **182 KB**) emit inline element stores instead of a zeroing loop / `rep stosq` / `.bss`. Lowering repeat zero-initializers to a counted loop or `rep stosq` should shrink both executables under ~16 KB.
2. **`--opt=1` runtime regressions on hot loops & recursion:** `--opt=1` shrinks `04_sha256_hash` by **8.3x** (277 KB -> 33 KB), yet runs ~9% slower on `04_sha256_hash` and ~24% slower on `01_fib_loops` on Windows x64 — motivating SSA IR + full GPR/XMM register allocation and peephole cleanup in Phase 1.
3. **Compile speed is already sub-35 ms end-to-end** on every workload including full stdlib parsing (`std.json`, `std.crypto`) and native PE/ELF emission.
