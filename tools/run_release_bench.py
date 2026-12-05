#!/usr/bin/env python3
"""Run repeatable local Release benchmarks and validate every PDF export."""

from __future__ import annotations

import argparse
import json
import math
import os
import platform
import re
import shlex
import statistics
import subprocess
import sys
import time
from pathlib import Path
from typing import Any

from generate_release_metadata import collect_installed_packages


RUN_COUNT = 5
PAGE_COUNT = 100
A4_WIDTH_POINTS = 210.0 * 72.0 / 25.4
A4_HEIGHT_POINTS = 297.0 * 72.0 / 25.4
MEDIA_BOX = re.compile(
    rb"/MediaBox\s*\[\s*([-+0-9.eE]+)\s+([-+0-9.eE]+)\s+"
    rb"([-+0-9.eE]+)\s+([-+0-9.eE]+)\s*\]"
)
PROGRESS_LINE = re.compile(r"^Progress:\s+(\d+)/(\d+)\s*$", re.MULTILINE)


class BenchmarkError(Exception):
    """Raised when a benchmark run is incomplete or invalid."""


def summarize_measurements(values: list[float]) -> dict[str, float | int]:
    if not values:
        raise BenchmarkError("measurement list is empty")
    if any(not isinstance(value, (int, float)) or not math.isfinite(value) or value < 0
           for value in values):
        raise BenchmarkError("measurements must be finite nonnegative numbers")
    ordered = sorted(float(value) for value in values)
    p95_index = math.ceil(0.95 * len(ordered)) - 1
    return {
        "count": len(ordered),
        "median": statistics.median(ordered),
        "p95": ordered[p95_index],
        "minimum": ordered[0],
        "maximum": ordered[-1],
    }


def parse_engine_output(output: str) -> dict[str, Any]:
    fields: dict[str, str] = {}
    for line in output.splitlines():
        if not line:
            continue
        if "=" not in line:
            raise BenchmarkError(f"invalid engine benchmark output line: {line!r}")
        key, value = line.split("=", 1)
        if key in fields:
            raise BenchmarkError(f"duplicate engine benchmark field: {key}")
        fields[key] = value

    string_fields = (
        "benchmark", "host", "cpu", "compiler", "target_architecture", "build_type",
        "configured_flags",
    )
    integer_fields = (
        "input_glyphs", "input_bytes", "variants_per_key", "path_commands_per_variant",
        "warmups", "iterations", "observed_pages",
    )
    float_fields = ("median_ms", "p95_ms")
    required = {*string_fields, *integer_fields, *float_fields}
    missing = sorted(required - fields.keys())
    if missing:
        raise BenchmarkError(f"missing engine benchmark field(s): {', '.join(missing)}")
    parsed: dict[str, Any] = {key: fields[key] for key in string_fields}
    try:
        parsed.update({key: int(fields[key]) for key in integer_fields})
        parsed.update({key: float(fields[key]) for key in float_fields})
    except ValueError as error:
        raise BenchmarkError(f"invalid numeric engine benchmark field: {error}") from error
    if parsed["benchmark"] != "hw_engine_generate" or parsed["build_type"] != "Release":
        raise BenchmarkError("engine benchmark must identify hw_engine_generate Release output")
    if parsed["input_glyphs"] != 2000 or parsed["input_bytes"] != 2000 or parsed["observed_pages"] != 1:
        raise BenchmarkError("engine benchmark workload differs from the fixed 2,000-glyph one-page input")
    if parsed["iterations"] <= 0 or parsed["warmups"] < 0:
        raise BenchmarkError("engine benchmark iteration counts are invalid")
    if any(not math.isfinite(parsed[key]) or parsed[key] < 0 for key in float_fields):
        raise BenchmarkError("engine benchmark timings must be finite nonnegative numbers")
    return parsed


def parse_export_result(command: list[str], pdf_bytes: bytes, stderr: str,
                        elapsed_seconds: float, peak_rss_bytes: int | None) -> dict[str, Any]:
    if not command or any(not isinstance(part, str) or not part for part in command):
        raise BenchmarkError("export command must contain nonempty string arguments")
    if not math.isfinite(elapsed_seconds) or elapsed_seconds <= 0:
        raise BenchmarkError("export elapsed time must be a finite positive number")
    if peak_rss_bytes is not None and peak_rss_bytes <= 0:
        raise BenchmarkError("peak RSS must be positive or unavailable")
    if not pdf_bytes.startswith(b"%PDF-"):
        raise BenchmarkError("export output is not a PDF")
    page_count_matches = re.findall(rb"/Count\s+(\d+)", pdf_bytes)
    if b"/Count 100" not in pdf_bytes or not page_count_matches:
        raise BenchmarkError("PDF does not declare 100 pages")
    if not any(int(count) == PAGE_COUNT for count in page_count_matches):
        raise BenchmarkError("PDF page tree does not contain 100 pages")

    media_boxes = list(MEDIA_BOX.finditer(pdf_bytes))
    if len(media_boxes) != PAGE_COUNT:
        raise BenchmarkError(f"PDF must contain exactly 100 MediaBox entries (found {len(media_boxes)})")
    for index, match in enumerate(media_boxes, 1):
        try:
            x1, y1, x2, y2 = (float(value) for value in match.groups())
        except ValueError as error:
            raise BenchmarkError(f"invalid MediaBox on page {index}") from error
        if not all(math.isfinite(value) for value in (x1, y1, x2, y2)):
            raise BenchmarkError(f"non-finite MediaBox on page {index}")
        width = x2 - x1
        height = y2 - y1
        if abs(width - A4_WIDTH_POINTS) > 0.5 or abs(height - A4_HEIGHT_POINTS) > 0.5:
            raise BenchmarkError(f"MediaBox on page {index} is not A4 portrait")

    progress = [(int(done), int(total)) for done, total in PROGRESS_LINE.findall(stderr)]
    expected_progress = [(index, PAGE_COUNT) for index in range(1, PAGE_COUNT + 1)]
    if progress != expected_progress:
        raise BenchmarkError("export progress must report every page from 1/100 through 100/100")
    return {
        "command": command,
        "elapsed_seconds": elapsed_seconds,
        "output_bytes": len(pdf_bytes),
        "pages": PAGE_COUNT,
        "media_box_count": len(media_boxes),
        "progress_count": len(progress),
        "progress_first": f"{progress[0][0]}/{progress[0][1]}",
        "progress_last": f"{progress[-1][0]}/{progress[-1][1]}",
        "peak_rss_bytes": peak_rss_bytes,
    }


def _validate_engine_run(run: dict[str, Any]) -> None:
    if not isinstance(run.get("command"), list) or not run["command"]:
        raise BenchmarkError("engine run is missing its command")
    elapsed = run.get("elapsed_seconds")
    if not isinstance(elapsed, (int, float)) or not math.isfinite(elapsed) or elapsed <= 0:
        raise BenchmarkError("engine run is missing a valid elapsed time")
    measurements = run.get("measurements")
    if not isinstance(measurements, dict):
        raise BenchmarkError("engine run is missing parsed measurements")
    for name in ("median_ms", "p95_ms", "input_glyphs", "iterations", "observed_pages"):
        if name not in measurements:
            raise BenchmarkError(f"engine run is missing measurement {name}")


def _validate_export_run(run: dict[str, Any]) -> None:
    required = ("command", "elapsed_seconds", "output_bytes", "pages", "media_box_count",
                "progress_count", "progress_first", "progress_last")
    missing = [name for name in required if name not in run]
    if missing:
        raise BenchmarkError(f"export run is missing measurement(s): {', '.join(missing)}")
    if run["pages"] != PAGE_COUNT or run["media_box_count"] != PAGE_COUNT:
        raise BenchmarkError("each export run must validate 100 PDF pages and 100 MediaBoxes")
    if run["progress_count"] != PAGE_COUNT or run["progress_first"] != "1/100" or run["progress_last"] != "100/100":
        raise BenchmarkError("each export run must include complete 1/100 through 100/100 progress")
    if not isinstance(run["output_bytes"], int) or run["output_bytes"] <= 0:
        raise BenchmarkError("export output size is missing or invalid")
    elapsed = run["elapsed_seconds"]
    if not isinstance(elapsed, (int, float)) or not math.isfinite(elapsed) or elapsed <= 0:
        raise BenchmarkError("export run is missing a valid elapsed time")


def render_report(metadata: dict[str, Any], engine_runs: list[dict[str, Any]],
                  export_runs: list[dict[str, Any]]) -> str:
    if len(engine_runs) != RUN_COUNT or len(export_runs) != RUN_COUNT:
        raise BenchmarkError("report requires exactly five independent Release runs for each workload")
    for run in engine_runs:
        _validate_engine_run(run)
    for run in export_runs:
        _validate_export_run(run)

    engine_elapsed = summarize_measurements([float(run["elapsed_seconds"]) for run in engine_runs])
    engine_medians = summarize_measurements([float(run["measurements"]["median_ms"]) for run in engine_runs])
    engine_p95s = summarize_measurements([float(run["measurements"]["p95_ms"]) for run in engine_runs])
    export_elapsed = summarize_measurements([float(run["elapsed_seconds"]) for run in export_runs])
    rss_samples = [run["peak_rss_bytes"] for run in engine_runs + export_runs
                   if run.get("peak_rss_bytes") is not None]
    rss_summary = summarize_measurements([float(sample) for sample in rss_samples]) if rss_samples else None

    lines = [
        "# M9 Release performance profile",
        "",
        f"Measured: {metadata.get('measured_at', 'unspecified')}",
        "",
        "## Environment",
        "",
    ]
    for key in sorted(metadata.get("environment", {})):
        lines.append(f"- {key}: {metadata['environment'][key]}")
    lines.extend([
        "",
        "## Method",
        "",
        "- Each workload ran in five independent Release processes; all five results are listed below.",
        "- Engine input: 2,000 synthetic `a` glyphs (2,000 bytes), seed `20261204`, one page, 10 authored variants, and 11 path commands per variant. Each process performs five warmups and 30 measured generation calls.",
        "- Export input: 1,800 newline-separated synthetic `a` glyphs (3,600 UTF-8 bytes), seed `20261204`, PDF output with ruled background.",
        "- Every exported PDF was checked for 100 pages, exactly 100 A4 portrait MediaBoxes, and progress records from 1/100 through 100/100.",
        f"- Peak RSS measurement: {metadata.get('rss_method', 'unavailable')}.",
        "- Timings are wall-clock process durations. This is a local run, not a cross-machine performance guarantee.",
        "",
        "## Engine generation",
        "",
        "| Run | Process time (s) | Inner median (ms) | Inner p95 (ms) | Command |",
        "|---:|---:|---:|---:|---|",
    ])
    for index, run in enumerate(engine_runs, 1):
        measurements = run["measurements"]
        command = _display_command(run["command"])
        lines.append(f"| {index} | {run['elapsed_seconds']:.6f} | {measurements['median_ms']:.6f} | "
                     f"{measurements['p95_ms']:.6f} | `{command}` |")
    lines.extend([
        "",
        f"Across five processes: elapsed median {engine_elapsed['median']:.6f} s, nearest-rank p95 {engine_elapsed['p95']:.6f} s, range {engine_elapsed['minimum']:.6f}–{engine_elapsed['maximum']:.6f} s; median of inner medians {engine_medians['median']:.6f} ms; median of inner p95 values {engine_p95s['median']:.6f} ms.",
        "",
        "## 100-page PDF export",
        "",
        "| Run | Process time (s) | PDF bytes | Validated pages | Peak RSS (bytes) | Command |",
        "|---:|---:|---:|---:|---:|---|",
    ])
    for index, run in enumerate(export_runs, 1):
        rss = "unavailable" if run.get("peak_rss_bytes") is None else str(run["peak_rss_bytes"])
        command = _display_command(run["command"])
        lines.append(f"| {index} | {run['elapsed_seconds']:.6f} | {run['output_bytes']} | "
                     f"{run['pages']} | {rss} | `{command}` |")
    lines.extend([
        "",
        f"Across five exports: elapsed median {export_elapsed['median']:.6f} s, nearest-rank p95 {export_elapsed['p95']:.6f} s, range {export_elapsed['minimum']:.6f}–{export_elapsed['maximum']:.6f} s.",
        "",
        f"Peak RSS across measured processes: {rss_summary['maximum']:.0f} bytes maximum ({rss_summary['count']} samples)." if rss_summary else "Peak RSS: unavailable; no supported host measurement tool was available.",
        "",
        "## Comparison and limitations",
        "",
        "The M2 baseline measures the in-memory generation API for 2,000 glyphs with the same synthetic profile shape and seed. Its per-process median generation value is comparable to the inner engine median here; the M9 process duration also includes process startup. The PDF export workload was not measured in M2, so there is no prior export result to compare.",
        "These workloads do not represent a typical handwritten document, scan import, GUI interaction, or 100-page generation-only run. Performance targets in `docs/QA.md` remain hypotheses, not acceptance thresholds.",
        "",
    ])
    return "\n".join(lines)


def _display_command(command: list[str]) -> str:
    display = list(command)
    if "--text" in display:
        index = display.index("--text")
        if index + 1 < len(display):
            display[index + 1] = "<fixed 3,600-byte synthetic input>"
    return shlex.join(display)


def _version(command: list[str]) -> str:
    try:
        completed = subprocess.run(command, check=False, capture_output=True, text=True, timeout=10)
    except (OSError, subprocess.TimeoutExpired):
        return "unavailable"
    text = (completed.stdout + completed.stderr).strip()
    return text.splitlines()[0] if completed.returncode == 0 and text else "unavailable"


def _host_cpu() -> str:
    if sys.platform == "darwin":
        value = _version(["sysctl", "-n", "machdep.cpu.brand_string"])
        if value != "unavailable":
            return value
    return platform.processor() or platform.machine() or "unavailable"


def _memory_bytes() -> int | None:
    if sys.platform == "darwin":
        value = _version(["sysctl", "-n", "hw.memsize"])
        try:
            return int(value)
        except ValueError:
            return None
    if sys.platform.startswith("linux"):
        try:
            for line in Path("/proc/meminfo").read_text(encoding="ascii").splitlines():
                if line.startswith("MemTotal:"):
                    return int(line.split()[1]) * 1024
        except (OSError, ValueError, IndexError):
            pass
    return None


def _time_wrapper() -> tuple[list[str], str]:
    if sys.platform == "darwin" and Path("/usr/bin/time").is_file():
        return ["/usr/bin/time", "-l"], "`/usr/bin/time -l` (maximum resident set size; bytes)"
    if sys.platform.startswith("linux") and Path("/usr/bin/time").is_file():
        return ["/usr/bin/time", "-v"], "`/usr/bin/time -v` (maximum resident set size; KiB converted to bytes)"
    return [], "unavailable (no supported `/usr/bin/time` mode)"


def _extract_peak_rss(stderr: str) -> int | None:
    if sys.platform == "darwin":
        match = re.search(r"^\s*(\d+)\s+maximum resident set size\s*$", stderr, re.MULTILINE)
        return int(match.group(1)) if match else None
    if sys.platform.startswith("linux"):
        match = re.search(r"^\s*Maximum resident set size \(kbytes\):\s*(\d+)\s*$", stderr, re.MULTILINE)
        return int(match.group(1)) * 1024 if match else None
    return None


def _run(command: list[str], time_prefix: list[str]) -> tuple[subprocess.CompletedProcess[str], float, list[str]]:
    actual_command = [*time_prefix, *command]
    started = time.perf_counter()
    try:
        completed = subprocess.run(actual_command, check=False, capture_output=True, text=True,
                                   encoding="utf-8", errors="replace")
    except OSError as error:
        raise BenchmarkError(f"cannot run {shlex.join(actual_command)}: {error}") from error
    elapsed = time.perf_counter() - started
    if completed.returncode != 0:
        raise BenchmarkError(
            f"command failed with exit {completed.returncode}: {shlex.join(actual_command)}\n"
            f"stdout:\n{completed.stdout}\nstderr:\n{completed.stderr}")
    return completed, elapsed, actual_command


def collect_environment(installed_root: Path, qt_version: str, rss_method: str,
                        vcpkg_root: Path) -> dict[str, Any]:
    packages = collect_installed_packages(installed_root)
    manifest_path = Path(__file__).resolve().parent.parent / "vcpkg.json"
    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as error:
        raise BenchmarkError(f"cannot read vcpkg baseline: {error}") from error
    return {
        "measured_at": time.strftime("%Y-%m-%d %H:%M:%S UTC", time.gmtime()),
        "environment": {
            "OS": f"{platform.system()} {platform.release()} ({platform.machine()})",
            "CPU": _host_cpu(),
            "RAM bytes": _memory_bytes() or "unavailable",
            "Python": platform.python_version(),
            "CMake": _version(["cmake", "--version"]),
            "Ninja": _version(["ninja", "--version"]),
            "vcpkg": _version([str(vcpkg_root / "vcpkg"), "version"]),
            "vcpkg baseline": manifest.get("builtin-baseline", "unavailable"),
            "Qt": qt_version,
            "Installed vcpkg packages": ", ".join(f"{package.name} {package.version}" for package in packages),
        },
        "rss_method": rss_method,
    }


def run_benchmarks(engine_bench: Path, cli: Path, profile: Path, installed_root: Path,
                   vcpkg_root: Path, qt_version: str, output_dir: Path,
                   report_path: Path) -> str:
    time_prefix, rss_method = _time_wrapper()
    metadata = collect_environment(installed_root, qt_version, rss_method, vcpkg_root)
    engine_runs: list[dict[str, Any]] = []
    export_runs: list[dict[str, Any]] = []
    output_dir.mkdir(parents=True, exist_ok=True)

    for _index in range(RUN_COUNT):
        command = [str(engine_bench)]
        completed, elapsed, actual_command = _run(command, time_prefix)
        measurements = parse_engine_output(completed.stdout)
        engine_runs.append({
            "command": actual_command,
            "elapsed_seconds": elapsed,
            "measurements": measurements,
            "peak_rss_bytes": _extract_peak_rss(completed.stderr),
        })

    engine_build = engine_runs[0]["measurements"]
    metadata["environment"].update({
        "C++ compiler": engine_build["compiler"],
        "Engine build type": engine_build["build_type"],
        "Engine configured flags": engine_build["configured_flags"],
        "Target architecture": engine_build["target_architecture"],
    })

    text = "a\n" * 1800
    run_output_dir = output_dir / f"run-{time.time_ns()}"
    run_output_dir.mkdir(parents=True, exist_ok=True)
    for index in range(1, RUN_COUNT + 1):
        pdf_path = (run_output_dir / f"100-page-export-{index}.pdf").resolve()
        command = [
            str(cli), "export", str(profile), "--text", text, "--seed", "20261204",
            "--format", "pdf", "--output", str(pdf_path), "--background", "ruled",
        ]
        completed, elapsed, actual_command = _run(command, time_prefix)
        try:
            pdf_bytes = pdf_path.read_bytes()
        except OSError as error:
            raise BenchmarkError(f"cannot read exported PDF {pdf_path}: {error}") from error
        export_runs.append(parse_export_result(
            command=actual_command,
            pdf_bytes=pdf_bytes,
            stderr=completed.stderr,
            elapsed_seconds=elapsed,
            peak_rss_bytes=_extract_peak_rss(completed.stderr),
        ))

    if all(run["peak_rss_bytes"] is None for run in engine_runs + export_runs):
        metadata["rss_method"] = "unavailable (host timer output did not expose peak RSS)"
    report = render_report(metadata, engine_runs, export_runs)
    report_path.parent.mkdir(parents=True, exist_ok=True)
    try:
        report_path.write_text(report, encoding="utf-8", newline="\n")
    except OSError as error:
        raise BenchmarkError(f"cannot write report {report_path}: {error}") from error
    return report


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine-bench", required=True, type=Path)
    parser.add_argument("--cli", required=True, type=Path, help="GUI-enabled Release hwcli executable")
    parser.add_argument("--profile", required=True, type=Path, help="synthetic generation profile")
    parser.add_argument("--installed-root", required=True, type=Path,
                        help="vcpkg installed triplet root for recording dependency versions")
    parser.add_argument("--vcpkg-root", type=Path,
                        default=Path(os.environ.get("VCPKG_ROOT", "")),
                        help="vcpkg checkout containing the vcpkg executable")
    parser.add_argument("--qt-version", required=True)
    parser.add_argument("--output-dir", type=Path, default=Path("out/benchmarks/m9"))
    parser.add_argument("--report", type=Path, default=Path("docs/benchmarks/M9-release-profile.md"))
    arguments = parser.parse_args(argv)
    repository_root = Path(__file__).resolve().parent.parent

    def rooted(path: Path) -> Path:
        return path if path.is_absolute() else (repository_root / path).resolve()

    try:
        report = run_benchmarks(
            engine_bench=rooted(arguments.engine_bench),
            cli=rooted(arguments.cli),
            profile=rooted(arguments.profile),
            installed_root=rooted(arguments.installed_root),
            vcpkg_root=rooted(arguments.vcpkg_root),
            qt_version=arguments.qt_version,
            output_dir=rooted(arguments.output_dir),
            report_path=rooted(arguments.report),
        )
    except BenchmarkError as error:
        print(f"release benchmark failed: {error}", file=sys.stderr)
        return 1
    print(f"wrote benchmark report to {rooted(arguments.report)}")
    print(f"validated {RUN_COUNT} engine runs and {RUN_COUNT} 100-page PDF exports")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
