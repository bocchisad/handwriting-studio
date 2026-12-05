import sys
import unittest
from pathlib import Path

REPOSITORY_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPOSITORY_ROOT / "tools"))

import run_release_bench as benchmark


def synthetic_engine_output():
    return "\n".join([
        "benchmark=hw_engine_generate",
        "host=macOS arm64",
        "cpu=Apple M2",
        "compiler=Apple Clang 21",
        "target_architecture=arm64",
        "build_type=Release",
        "configured_flags=-O3",
        "input_glyphs=2000",
        "input_bytes=2000",
        "variants_per_key=10",
        "path_commands_per_variant=11",
        "warmups=5",
        "iterations=30",
        "observed_pages=1",
        "median_ms=0.94",
        "p95_ms=1.08",
    ])


def synthetic_pdf_and_progress():
    page = b"/MediaBox [0 0 595.28 841.89]"
    pdf = b"%PDF-1.7\n/Count 100\n" + b"\n".join([page] * 100)
    progress = "\n".join(f"Progress: {index}/100" for index in range(1, 101))
    return pdf, progress


class ReleaseBenchTests(unittest.TestCase):
    def test_summary_uses_median_nearest_rank_p95_and_range(self):
        summary = benchmark.summarize_measurements([1.0, 5.0, 2.0, 4.0, 3.0])

        self.assertEqual(summary, {
            "count": 5, "median": 3.0, "p95": 5.0, "minimum": 1.0, "maximum": 5.0,
        })

    def test_summary_rejects_missing_nonfinite_and_negative_samples(self):
        for values in ([], [1.0, float("nan")], [float("inf")], [-0.1]):
            with self.subTest(values=values), self.assertRaises(benchmark.BenchmarkError):
                benchmark.summarize_measurements(values)

    def test_engine_output_requires_all_numeric_measurements(self):
        parsed = benchmark.parse_engine_output(synthetic_engine_output())
        self.assertEqual(parsed["input_glyphs"], 2000)
        self.assertEqual(parsed["iterations"], 30)
        with self.assertRaisesRegex(benchmark.BenchmarkError, "missing engine benchmark field"):
            benchmark.parse_engine_output(synthetic_engine_output().replace("p95_ms=1.08", ""))

    def test_export_result_requires_100_a4_pages_and_complete_progress(self):
        pdf, progress = synthetic_pdf_and_progress()
        result = benchmark.parse_export_result(
            command=["hwcli", "export"], pdf_bytes=pdf, stderr=progress,
            elapsed_seconds=2.5, peak_rss_bytes=123456)

        self.assertEqual(result["pages"], 100)
        self.assertEqual(result["progress_count"], 100)
        self.assertEqual(result["output_bytes"], len(pdf))
        with self.assertRaisesRegex(benchmark.BenchmarkError, "MediaBox"):
            benchmark.parse_export_result(
                command=["hwcli", "export"], pdf_bytes=pdf.replace(b"841.89", b"800.00", 1),
                stderr=progress, elapsed_seconds=2.5, peak_rss_bytes=None)
        with self.assertRaisesRegex(benchmark.BenchmarkError, "progress"):
            benchmark.parse_export_result(
                command=["hwcli", "export"], pdf_bytes=pdf,
                stderr=progress.replace("Progress: 100/100", ""),
                elapsed_seconds=2.5, peak_rss_bytes=None)

    def test_report_rejects_missing_runs_and_renders_summary_from_results(self):
        pdf, progress = synthetic_pdf_and_progress()
        engine_run = {
            "command": ["hw_engine_bench"], "elapsed_seconds": 0.2,
            "measurements": benchmark.parse_engine_output(synthetic_engine_output()),
        }
        export_run = benchmark.parse_export_result(
            command=["hwcli", "export"], pdf_bytes=pdf, stderr=progress,
            elapsed_seconds=2.5, peak_rss_bytes=None)
        with self.assertRaisesRegex(benchmark.BenchmarkError, "exactly five"):
            benchmark.render_report({"environment": "synthetic"}, [engine_run], [export_run])

        report = benchmark.render_report(
            {"environment": {"host": "synthetic"}}, [engine_run] * 5, [export_run] * 5)
        self.assertIn("five independent Release processes", report)
        self.assertIn("exactly 100 A4 portrait MediaBoxes", report)
        self.assertIn("Peak RSS: unavailable", report)


if __name__ == "__main__":
    unittest.main()
