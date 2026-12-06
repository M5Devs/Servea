#!/usr/bin/env python3
"""Integration tests for servea-guard.

Run via ``make test``. Only the Python standard library is used.
"""

import json
import os
import re
import signal
import socket
import subprocess
import sys
import time
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GUARD = os.path.join(ROOT, "toolkit", "guard", "servea-guard")
PY = sys.executable

TS_RE = re.compile(r"^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$")
EVENTS = {"start", "sample", "violation", "signal", "exit", "error"}

BUSY = "import time\nt=time.time()\nwhile time.time()-t < {seconds}: pass\n"
STUBBORN = (
    "import signal,time\n"
    "signal.signal(signal.SIGTERM, signal.SIG_IGN)\n"
    "t=time.time()\n"
    "while time.time()-t < {seconds}: pass\n"
)
CONNECT = (
    "import socket,time\n"
    "s=socket.create_connection(('127.0.0.1',{port}))\n"
    "time.sleep({seconds})\n"
)


def run_guard(args, timeout=30):
    return subprocess.run(
        [GUARD] + args,
        capture_output=True,
        text=True,
        timeout=timeout,
        cwd=ROOT,
    )


def parse_events(stdout):
    events = []
    for line in stdout.splitlines():
        line = line.strip()
        if line:
            events.append(json.loads(line))
    return events


def setUpModule():
    if not os.path.exists(GUARD):
        raise RuntimeError("servea-guard is not built; run `make` first")


class GuardTestCase(unittest.TestCase):
    def events(self, proc):
        events = parse_events(proc.stdout)
        self.assertTrue(events, "no JSON events were emitted")
        for event in events:
            self.assertEqual(event.get("schema"), "servea.guard.v1")
            self.assertIn(event.get("event"), EVENTS)
            self.assertRegex(event.get("ts", ""), TS_RE)
        return events

    def only(self, events, name):
        return [event for event in events if event.get("event") == name]


class CliTests(GuardTestCase):
    def test_version(self):
        proc = run_guard(["--version"])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertTrue(proc.stdout.startswith("servea-guard "))

    def test_help(self):
        proc = run_guard(["--help"])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("Usage:", proc.stdout)

    def test_no_target(self):
        proc = run_guard([])
        self.assertEqual(proc.returncode, 1)
        self.assertIn("no command or --pid", proc.stderr)

    def test_unknown_option(self):
        proc = run_guard(["--bogus", "--", "true"])
        self.assertEqual(proc.returncode, 1)
        self.assertIn("unknown option", proc.stderr)

    def test_pid_and_command_conflict(self):
        proc = run_guard(["--pid", "1", "--", "true"])
        self.assertEqual(proc.returncode, 1)

    def test_missing_pid(self):
        proc = run_guard(["--json", "--pid", "999999999"])
        self.assertEqual(proc.returncode, 1)
        events = self.events(proc)
        errors = self.only(events, "error")
        self.assertTrue(errors)
        self.assertIn("does not exist", errors[0]["message"])


class SupervisionTests(GuardTestCase):
    def test_short_burst_exits_cleanly(self):
        proc = run_guard(
            ["--json", "--interval-ms", "100", "--cpu-threshold", "50",
             "--sustained-sec", "2", "--", PY, "-c",
             BUSY.format(seconds=0.3)]
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        events = self.events(proc)
        self.assertFalse(self.only(events, "violation"))
        exit_event = self.only(events, "exit")[0]
        self.assertFalse(exit_event["killed_by_guard"])
        self.assertEqual(exit_event["status"], "exited")

    def test_sustained_cpu_is_force_killed(self):
        proc = run_guard(
            ["--json", "--interval-ms", "200", "--cpu-threshold", "50",
             "--sustained-sec", "1", "--grace-ms", "200", "--", PY, "-c",
             STUBBORN.format(seconds=10)],
            timeout=25,
        )
        self.assertEqual(proc.returncode, 2, proc.stderr)
        events = self.events(proc)
        violations = self.only(events, "violation")
        self.assertTrue(violations)
        self.assertEqual(violations[0]["reason"], "sustained_cpu")
        self.assertFalse(violations[0]["dry_run"])
        signals = [event["signal"] for event in self.only(events, "signal")]
        self.assertIn("SIGTERM", signals)
        self.assertIn("SIGKILL", signals)
        exit_event = self.only(events, "exit")[0]
        self.assertTrue(exit_event["killed_by_guard"])
        self.assertEqual(exit_event["status"], "killed")

    def test_dry_run_reports_without_killing(self):
        proc = run_guard(
            ["--json", "--dry-run", "--interval-ms", "200",
             "--cpu-threshold", "50", "--sustained-sec", "1", "--", PY, "-c",
             BUSY.format(seconds=2.5)],
            timeout=25,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        events = self.events(proc)
        violations = self.only(events, "violation")
        self.assertEqual(len(violations), 1)
        self.assertTrue(violations[0]["dry_run"])
        self.assertEqual(violations[0]["action"], "would_terminate")
        self.assertFalse(self.only(events, "signal"))
        exit_event = self.only(events, "exit")[0]
        self.assertFalse(exit_event["killed_by_guard"])
        self.assertEqual(exit_event["status"], "exited")

    def test_attach_mode_kills_target(self):
        child = subprocess.Popen([PY, "-c", STUBBORN.format(seconds=10)])
        try:
            time.sleep(0.2)
            proc = run_guard(
                ["--json", "--pid", str(child.pid), "--interval-ms", "200",
                 "--cpu-threshold", "50", "--sustained-sec", "1",
                 "--grace-ms", "200"],
                timeout=25,
            )
            self.assertEqual(proc.returncode, 2, proc.stderr)
            events = self.events(proc)
            start = self.only(events, "start")[0]
            self.assertEqual(start["mode"], "attach")
            self.assertEqual(start["pid"], child.pid)
            self.assertFalse(start["policy"]["group_mode"])
            self.assertTrue(self.only(events, "violation"))
            self.assertTrue(self.only(events, "exit")[0]["killed_by_guard"])
            child.wait(timeout=5)
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()

    def test_rlimit_as_is_reported_and_applied(self):
        proc = run_guard(
            ["--json", "--rlimit-as-mb", "64", "--", PY, "-c",
             "b = bytearray(256 * 1024 * 1024)"]
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        events = self.events(proc)
        start = self.only(events, "start")[0]
        self.assertEqual(start["limits"]["as_mb"], 64)


class MiningPortTests(GuardTestCase):
    def _listener(self):
        for port in (3333, 4444, 5555, 7777, 14444):
            sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            try:
                sock.bind(("127.0.0.1", port))
                sock.listen(5)
                return sock, port
            except OSError:
                sock.close()
        return None, None

    def test_mining_port_triggers_enforcement(self):
        listener, port = self._listener()
        if listener is None:
            self.skipTest("no Stratum mining port available for the test")
        try:
            proc = run_guard(
                ["--json", "--block-mining-ports", "--interval-ms", "100",
                 "--cpu-threshold", "99", "--sustained-sec", "300",
                 "--grace-ms", "200", "--", PY, "-c",
                 CONNECT.format(port=port, seconds=6)],
                timeout=25,
            )
        finally:
            listener.close()

        self.assertEqual(proc.returncode, 2, proc.stderr)
        events = self.events(proc)
        violations = self.only(events, "violation")
        self.assertTrue(violations)
        self.assertEqual(violations[0]["reason"], "mining_port")
        self.assertEqual(violations[0]["port"], port)
        self.assertTrue(self.only(events, "signal"))
        self.assertTrue(self.only(events, "exit")[0]["killed_by_guard"])

    def test_mining_ports_ignored_without_flag(self):
        listener, port = self._listener()
        if listener is None:
            self.skipTest("no Stratum mining port available for the test")
        try:
            proc = run_guard(
                ["--json", "--interval-ms", "100", "--cpu-threshold", "99",
                 "--sustained-sec", "300", "--", PY, "-c",
                 CONNECT.format(port=port, seconds=1.5)],
                timeout=25,
            )
        finally:
            listener.close()

        self.assertEqual(proc.returncode, 0, proc.stderr)
        events = self.events(proc)
        self.assertFalse(self.only(events, "violation"))
        self.assertFalse(self.only(events, "signal"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
