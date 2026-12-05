# M9 Release performance profile

Measured: 2026-12-04 20:45:41 UTC

## Environment

- C++ compiler: 21.0.0 (clang-2100.1.1.101)
- CMake: cmake version 4.5.1
- CPU: Apple M2
- Engine build type: Release
- Engine configured flags:  -O3 -DNDEBUG -std=c++23 -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion
- Installed vcpkg packages: gtest 1.18.0, libzip 1.11.4, nlohmann-json 3.12.0, openssl 3.5.10, pugixml 1.16, utf8proc 2.12.0, vcpkg-cmake 2026-11-09, vcpkg-cmake-config 2026-07-21, vcpkg-cmake-get-vars 2025-05-29, zlib 1.4
- Ninja: 1.13.2
- OS: Darwin 27.0.0 (arm64)
- Python: 3.15.2
- Qt: 6.12.0
- RAM bytes: 17179869184
- Target architecture: arm64
- vcpkg: vcpkg package management program version 2026-11-30-43a535d19973ad34883828ded8ccac274e6905ed
- vcpkg baseline: 259647f0608545963fa235c5829cfd4db3d28acf

## Method

- Each workload ran in five independent Release processes; all five results are listed below.
- Engine input: 2,000 synthetic `a` glyphs (2,000 bytes), seed `20261204`, one page, 10 authored variants, and 11 path commands per variant. Each process performs five warmups and 30 measured generation calls.
- Export input: 1,800 newline-separated synthetic `a` glyphs (3,600 UTF-8 bytes), seed `20261204`, PDF output with ruled background.
- Every exported PDF was checked for 100 pages, exactly 100 A4 portrait MediaBoxes, and progress records from 1/100 through 100/100.
- Peak RSS measurement: `/usr/bin/time -l` (maximum resident set size; bytes).
- Timings are wall-clock process durations. This is a local run, not a cross-machine performance guarantee.

## Engine generation

| Run | Process time (s) | Inner median (ms) | Inner p95 (ms) | Command |
|---:|---:|---:|---:|---|
| 1 | 0.039807 | 0.909104 | 1.251960 | `/usr/bin/time -l '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/out/build/release/hw_engine_bench'` |
| 2 | 0.041787 | 0.982417 | 1.006670 | `/usr/bin/time -l '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/out/build/release/hw_engine_bench'` |
| 3 | 0.040155 | 0.933584 | 0.969291 | `/usr/bin/time -l '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/out/build/release/hw_engine_bench'` |
| 4 | 0.038340 | 0.909042 | 0.913584 | `/usr/bin/time -l '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/out/build/release/hw_engine_bench'` |
| 5 | 0.037853 | 0.923313 | 0.934417 | `/usr/bin/time -l '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/out/build/release/hw_engine_bench'` |

Across five processes: elapsed median 0.039807 s, nearest-rank p95 0.041787 s, range 0.037853–0.041787 s; median of inner medians 0.923313 ms; median of inner p95 values 0.969291 ms.

## 100-page PDF export

| Run | Process time (s) | PDF bytes | Validated pages | Peak RSS (bytes) | Command |
|---:|---:|---:|---:|---:|---|
| 1 | 0.280232 | 327865 | 100 | 47857664 | `/usr/bin/time -l '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/out/build/gui-release/hwcli' export '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/examples/synthetic-generation-profile' --text '<fixed 3,600-byte synthetic input>' --seed 20261204 --format pdf --output '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/out/benchmarks/m9/run-1796417141792977000/100-page-export-1.pdf' --background ruled` |
| 2 | 0.280273 | 327865 | 100 | 47792128 | `/usr/bin/time -l '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/out/build/gui-release/hwcli' export '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/examples/synthetic-generation-profile' --text '<fixed 3,600-byte synthetic input>' --seed 20261204 --format pdf --output '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/out/benchmarks/m9/run-1796417141792977000/100-page-export-2.pdf' --background ruled` |
| 3 | 0.258313 | 327865 | 100 | 47874048 | `/usr/bin/time -l '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/out/build/gui-release/hwcli' export '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/examples/synthetic-generation-profile' --text '<fixed 3,600-byte synthetic input>' --seed 20261204 --format pdf --output '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/out/benchmarks/m9/run-1796417141792977000/100-page-export-3.pdf' --background ruled` |
| 4 | 0.279268 | 327865 | 100 | 47792128 | `/usr/bin/time -l '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/out/build/gui-release/hwcli' export '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/examples/synthetic-generation-profile' --text '<fixed 3,600-byte synthetic input>' --seed 20261204 --format pdf --output '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/out/benchmarks/m9/run-1796417141792977000/100-page-export-4.pdf' --background ruled` |
| 5 | 0.258244 | 327865 | 100 | 47874048 | `/usr/bin/time -l '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/out/build/gui-release/hwcli' export '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/examples/synthetic-generation-profile' --text '<fixed 3,600-byte synthetic input>' --seed 20261204 --format pdf --output '/Users/gothscum/Documents/проекты/HandwritingStudio/.worktrees/handwriting-studio-m1/out/benchmarks/m9/run-1796417141792977000/100-page-export-5.pdf' --background ruled` |

Across five exports: elapsed median 0.279268 s, nearest-rank p95 0.280273 s, range 0.258244–0.280273 s.

Peak RSS across measured processes: 47874048 bytes maximum (10 samples).

## Comparison and limitations

The M2 baseline measures the in-memory generation API for 2,000 glyphs with the same synthetic profile shape and seed. Its per-process median generation value is comparable to the inner engine median here; the M9 process duration also includes process startup. The PDF export workload was not measured in M2, so there is no prior export result to compare.
These workloads do not represent a typical handwritten document, scan import, GUI interaction, or 100-page generation-only run. Performance targets in `docs/QA.md` remain hypotheses, not acceptance thresholds.
