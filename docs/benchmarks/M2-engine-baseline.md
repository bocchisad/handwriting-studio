# M2 engine Release baseline

Measured 2026-12-04 on the active development host. This is an observed local baseline for comparison on the same machine and toolchain; it is not a cross-platform performance guarantee or an acceptance threshold.

## Environment

- OS: macOS 27.0.1, arm64
- CPU: Apple M2; RAM: 16 GiB
- Compiler: Apple Clang 21.0.0.21000101 (`clang-2100.1.1.101`)
- CMake: 4.5.1; Ninja: 1.13.2
- vcpkg baseline: `259647f0608545963fa235c5829cfd4db3d28acf`
- Unicode dependency: utf8proc 2.12.0
- Configuration: Release, C++23
- `hw_engine_bench` compile flags: `-O3 -DNDEBUG -std=c++23 -arch arm64 -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion` (plus generated include/definition arguments)

## Workload and method

- In-memory synthetic profile with one key, `a`, and 10 authored outline variants. Variant weights are 1 through 10; each path has 11 commands.
- Input: 2,000 ASCII `a` glyphs (2,000 bytes), seed `20261204`.
- Page: 2,500 × 40 mm, 5 mm margins, 2 mm em, 3 mm line height; output is exactly one page.
- The measured call includes profile validation, trie construction, variant choice, text layout, path transformation, and scene allocation. It excludes profile file I/O and JSON serialization.
- Each process performs 5 warmup calls and 30 timed calls. Five independent processes were run. The reported per-process p95 is the nearest-rank 95th percentile of its 30 measured durations.

| Process | Median (ms) | p95 (ms) | Pages |
|---:|---:|---:|---:|
| 1 | 1.211350 | 1.452330 | 1 |
| 2 | 0.952333 | 1.097750 | 1 |
| 3 | 0.938000 | 1.077250 | 1 |
| 4 | 0.937229 | 0.990292 | 1 |
| 5 | 0.938729 | 1.045000 | 1 |

Across the five processes, the median of process medians was **0.938729 ms** and the median of process p95 values was **1.077250 ms**. Process medians ranged from 0.937229 to 1.211350 ms, showing one slower process in this short run. The 2,000-glyph workload is not representative of a 100-page project, rendering, or export. Peak RSS and allocation counts were not measured.
