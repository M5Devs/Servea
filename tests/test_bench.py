#!/usr/bin/env python3
"""Integration tests for servea-bench.

Run via ``make test``. Only the Python standard library is used.
"""

import json
import os
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.path.join(ROOT, "toolkit", "bench", "servea-bench")

# Fast, offline-friendly flags shared by most tests.
FAST = [
    "--cpu-seconds", "1",
    "--threads", "2",
    "--disk-mb", "4",
    "--mem-probe-mb", "8",
    "--skip-net",
]


def run(args, timeout=120):
    return subprocess.run(
        [BIN] + args,
        capture_output=True,
        text=True,
        timeout=timeout,
        cwd=ROOT,
    )


def setUpModule():
    if not os.path.exists(BIN):
        raise RuntimeError("servea-bench is not built; run `make` first")


class JsonSchemaTests(unittest.TestCase):
    """One real run, then many assertions over its JSON document."""

    @classmethod
    def setUpClass(cls):
        cls.tmpdir = tempfile.mkdtemp(prefix="servea-bench-test-")
        cls.proc = run(FAST + ["--disk-dir", cls.tmpdir, "--json"])
        cls.raw = cls.proc.stdout
        cls.data = json.loads(cls.raw) if cls.raw.strip() else {}

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmpdir, ignore_errors=True)

    def test_exit_code_and_stderr(self):
        self.assertEqual(self.proc.returncode, 0, self.proc.stderr)

    def test_stdout_is_single_json_line(self):
        self.assertEqual(len(self.raw.strip().splitlines()), 1)

    def test_no_non_finite_numbers(self):
        for token in ("NaN", "Infinity", "-Infinity"):
            self.assertNotIn(token, self.raw)

    def test_top_level(self):
        self.assertEqual(self.data["schema"], "servea.bench.v1")
        self.assertIsInstance(self.data["version"], str)
        self.assertTrue(self.data["version"])
        self.assertIs(self.data["ok"], True)
        for key in ("timestamp", "hostname", "kernel", "arch"):
            self.assertIsInstance(self.data[key], str)
            self.assertTrue(self.data[key])
        self.assertRegex(
            self.data["timestamp"], r"^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$"
        )
        self.assertIsInstance(self.data["errors"], list)
        self.assertEqual(self.data["errors"], [])

    def test_cpu(self):
        cpu = self.data["cpu"]
        self.assertIs(cpu["ran"], True)
        self.assertIs(cpu["ok"], True)
        self.assertIsNone(cpu["error"])
        self.assertIsInstance(cpu["logical_cores"], int)
        self.assertGreaterEqual(cpu["logical_cores"], 1)
        self.assertIsInstance(cpu["threads"], int)
        self.assertEqual(cpu["threads"], 2)
        self.assertGreater(cpu["iterations"], 0)
        self.assertGreater(cpu["score_mops"], 0)
        self.assertGreater(cpu["ops_per_sec"], 0)
        self.assertGreaterEqual(cpu["duration_s"], 0.5)
        self.assertIsInstance(cpu["model"], str)
        self.assertIsInstance(cpu["checksum"], int)

    def test_ram(self):
        ram = self.data["ram"]
        self.assertIs(ram["ran"], True)
        self.assertIs(ram["ok"], True)
        self.assertGreater(ram["total_mb"], 0)
        self.assertGreaterEqual(ram["available_mb"], 0)
        self.assertGreaterEqual(ram["free_mb"], 0)
        self.assertIsInstance(ram["allocatable_mb"], int)
        self.assertGreaterEqual(ram["allocatable_mb"], 0)
        self.assertLessEqual(ram["allocatable_mb"], 8)

    def test_disk(self):
        disk = self.data["disk"]
        self.assertIs(disk["ran"], True)
        self.assertIs(disk["skipped"], False)
        self.assertIs(disk["ok"], True)
        self.assertIs(disk["fsync"], True)
        self.assertIs(disk["verified"], True)
        self.assertGreater(disk["write_mb_s"], 0)
        self.assertGreater(disk["read_mb_s"], 0)
        self.assertEqual(disk["size_mb"], 4)
        self.assertEqual(disk["bytes"], 4 * 1024 * 1024)
        self.assertEqual(disk["dir"], self.tmpdir)

    def test_network_skipped(self):
        net = self.data["network"]
        self.assertIs(net["skipped"], True)
        self.assertIs(net["ran"], False)
        self.assertIs(net["ok"], True)
        self.assertIsNone(net["error"])
        self.assertEqual(net["latency_ms"], 0)
        self.assertEqual(net["download_mbps"], 0)
        self.assertEqual(net["bytes"], 0)

    def test_temp_file_removed(self):
        self.assertEqual(os.listdir(self.tmpdir), [])


class CliTests(unittest.TestCase):
    def test_version(self):
        proc = run(["--version"])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertTrue(proc.stdout.startswith("servea-bench "))

    def test_help(self):
        proc = run(["--help"])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("Usage: servea-bench", proc.stdout)

    def test_unknown_option(self):
        proc = run(["--definitely-not-an-option"])
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("unknown option", proc.stderr)

    def test_invalid_number(self):
        proc = run(["--cpu-seconds", "many"])
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("invalid --cpu-seconds", proc.stderr)

    def test_missing_value(self):
        proc = run(["--disk-mb"])
        self.assertNotEqual(proc.returncode, 0)

    def test_skip_flags(self):
        proc = run(
            ["--json", "--skip-net", "--cpu-seconds", "0", "--disk-mb", "0",
             "--mem-probe-mb", "0"]
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        data = json.loads(proc.stdout)
        self.assertIs(data["cpu"]["ran"], False)
        self.assertIs(data["disk"]["skipped"], True)
        self.assertIs(data["network"]["skipped"], True)
        self.assertIsNone(data["ram"]["allocatable_mb"])
        self.assertIs(data["ok"], True)

    def test_net_endpoint_option(self):
        proc = run(
            ["--json", "--skip-net", "--cpu-seconds", "0", "--disk-mb", "0",
             "--mem-probe-mb", "0", "--net-endpoint", "127.0.0.1:8080"]
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        data = json.loads(proc.stdout)
        self.assertEqual(data["network"]["host"], "127.0.0.1")
        self.assertEqual(data["network"]["port"], "8080")

    def test_bad_disk_dir_reports_error(self):
        with tempfile.TemporaryDirectory() as tmp:
            missing = os.path.join(tmp, "missing")
            proc = run(
                ["--json", "--skip-net", "--cpu-seconds", "0", "--disk-mb", "1",
                 "--mem-probe-mb", "0", "--disk-dir", missing]
            )
            self.assertEqual(proc.returncode, 2, proc.stderr)
            data = json.loads(proc.stdout)
            self.assertIs(data["ok"], False)
            self.assertIs(data["disk"]["ok"], False)
            self.assertTrue(data["errors"])
            self.assertFalse(os.path.exists(missing))

    def test_json_is_parseable_with_failures(self):
        with tempfile.TemporaryDirectory() as tmp:
            proc = run(
                ["--json", "--skip-net", "--cpu-seconds", "0", "--disk-mb", "1",
                 "--mem-probe-mb", "0", "--disk-dir",
                 os.path.join(tmp, "nope")]
            )
            json.loads(proc.stdout)  # must not raise


class HumanOutputTests(unittest.TestCase):
    def test_human_report(self):
        proc = run(
            ["--skip-net", "--cpu-seconds", "1", "--threads", "1",
             "--disk-mb", "2", "--mem-probe-mb", "4"]
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        for token in ("Servea Bench", "CPU", "RAM", "Disk", "Network",
                      "skipped", "result: OK"):
            self.assertIn(token, proc.stdout)
        self.assertIn("Mops/s", proc.stdout)
        self.assertIn("MB/s", proc.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
