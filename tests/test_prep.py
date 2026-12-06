#!/usr/bin/env python3
"""Integration tests for toolkit/prep/servea-linux-prep.sh.

The tests run the real script in --dry-run mode against mocked os-release
files and a temporary --output-dir, so no host state is modified.
"""

import os
import shutil
import stat
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCRIPT = os.path.join(ROOT, "toolkit", "prep", "servea-linux-prep.sh")
FIXTURES = os.path.join(ROOT, "tests", "fixtures", "os-release")
BASH = shutil.which("bash") or "/bin/bash"
SH = shutil.which("sh") or "/bin/sh"

DISTROS = {
    "ubuntu": {
        "family": "debian",
        "install": "apt-get install -y podman wireguard-tools build-essential",
        "service": "servea-guard.service",
    },
    "debian": {
        "family": "debian",
        "install": "apt-get install -y podman wireguard-tools build-essential",
        "service": "servea-guard.service",
    },
    "alpine": {
        "family": "alpine",
        "install": "apk add --no-cache podman wireguard-tools build-base",
        "service": "servea-guard",
    },
    "arch": {
        "family": "arch",
        "install": "pacman -S --noconfirm --needed podman wireguard-tools base-devel",
        "service": "servea-guard.service",
    },
    "fedora": {
        "family": "fedora",
        "install": "dnf install -y podman wireguard-tools gcc make",
        "service": "servea-guard.service",
    },
}


def fixture(name):
    return os.path.join(FIXTURES, name + ".txt")


def run_prep(args, timeout=30):
    return subprocess.run(
        [BASH, SCRIPT] + args,
        capture_output=True,
        text=True,
        timeout=timeout,
        cwd=ROOT,
    )


def base_args(distro, output_dir=None):
    args = [
        "--mode", "easy",
        "--dry-run",
        "--runtime", "podman",
        "--os-release", fixture(distro),
        "--user", "servea",
    ]
    if output_dir is not None:
        args.extend(["--output-dir", output_dir])
    return args


class SyntaxTests(unittest.TestCase):
    def test_bash_syntax(self):
        proc = subprocess.run([BASH, "-n", SCRIPT], capture_output=True, text=True)
        self.assertEqual(proc.returncode, 0, proc.stderr)

    def test_sh_syntax(self):
        proc = subprocess.run([SH, "-n", SCRIPT], capture_output=True, text=True)
        self.assertEqual(proc.returncode, 0, proc.stderr)

    def test_help(self):
        proc = run_prep(["--help"])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        for flag in ("--mode", "--dry-run", "--os-release", "--user",
                     "--output-dir", "--runtime"):
            self.assertIn(flag, proc.stdout)


class DistroTests(unittest.TestCase):
    def check_distro(self, name):
        case = DISTROS[name]
        with tempfile.TemporaryDirectory() as tmp:
            proc = run_prep(base_args(name, tmp))
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn("[dry-run]", proc.stdout)
            self.assertIn(case["install"], proc.stdout)
            self.assertIn(
                "cgroup v2", (proc.stdout + proc.stderr).lower()
            )

            path = os.path.join(tmp, case["service"])
            self.assertTrue(os.path.isfile(path), path)
            with open(path, encoding="utf-8") as handle:
                content = handle.read()

            if case["family"] == "alpine":
                self.assertTrue(content.startswith("#!/sbin/openrc-run"))
                self.assertIn('command="/usr/local/bin/servea-guard"', content)
                self.assertIn('command_user="servea"', content)
                self.assertIn("depend()", content)
                self.assertEqual(
                    stat.S_IMODE(os.stat(path).st_mode), 0o755
                )
            else:
                self.assertIn("[Unit]", content)
                self.assertIn("[Service]", content)
                self.assertIn(
                    "ExecStart=/usr/local/bin/servea-guard", content
                )
                self.assertIn("User=servea", content)
                self.assertIn("Restart=on-failure", content)
                self.assertIn("WantedBy=multi-user.target", content)
                self.assertEqual(
                    stat.S_IMODE(os.stat(path).st_mode), 0o644
                )

    def test_ubuntu(self):
        self.check_distro("ubuntu")

    def test_debian(self):
        self.check_distro("debian")

    def test_alpine(self):
        self.check_distro("alpine")

    def test_arch(self):
        self.check_distro("arch")

    def test_fedora(self):
        self.check_distro("fedora")


class OptionsTests(unittest.TestCase):
    def test_docker_runtime_override(self):
        with tempfile.TemporaryDirectory() as tmp:
            proc = run_prep([
                "--mode", "easy", "--dry-run", "--runtime", "docker",
                "--os-release", fixture("debian"), "--user", "servea",
                "--output-dir", tmp,
            ])
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn(
                "apt-get install -y docker.io wireguard-tools build-essential",
                proc.stdout,
            )

    def test_custom_guard_and_workload_paths(self):
        with tempfile.TemporaryDirectory() as tmp:
            proc = run_prep([
                "--mode", "easy", "--dry-run", "--runtime", "podman",
                "--os-release", fixture("debian"), "--user", "servea",
                "--output-dir", tmp,
                "--guard-bin", "/opt/servea/servea-guard",
                "--workload", "/opt/servea/servea-node",
            ])
            self.assertEqual(proc.returncode, 0, proc.stderr)
            path = os.path.join(tmp, "servea-guard.service")
            with open(path, encoding="utf-8") as handle:
                content = handle.read()
            self.assertIn("ExecStart=/opt/servea/servea-guard", content)
            self.assertIn("SERVEA_WORKLOAD=/opt/servea/servea-node", content)

    def test_advanced_prints_plan(self):
        with tempfile.TemporaryDirectory() as tmp:
            proc = run_prep([
                "--mode", "advanced", "--dry-run", "--runtime", "podman",
                "--os-release", fixture("arch"), "--user", "servea",
                "--output-dir", tmp,
            ])
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn("planned commands", proc.stdout)
            self.assertIn("package manager: pacman", proc.stdout)
            self.assertIn("service file:", proc.stdout)

    def test_dry_run_without_output_dir_prints_unit(self):
        proc = run_prep([
            "--mode", "easy", "--dry-run", "--runtime", "podman",
            "--os-release", fixture("ubuntu"), "--user", "servea",
        ])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn(
            "would write /etc/systemd/system/servea-guard.service",
            proc.stdout,
        )
        self.assertIn("[Unit]", proc.stdout)
        self.assertIn("WantedBy=multi-user.target", proc.stdout)

    def test_alpine_default_path_is_openrc(self):
        proc = run_prep([
            "--mode", "easy", "--dry-run", "--runtime", "podman",
            "--os-release", fixture("alpine"), "--user", "servea",
        ])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("would write /etc/init.d/servea-guard", proc.stdout)
        self.assertIn("#!/sbin/openrc-run", proc.stdout)

    def test_equals_form(self):
        with tempfile.TemporaryDirectory() as tmp:
            proc = run_prep([
                "--mode=easy", "--dry-run", "--runtime=podman",
                "--os-release=" + fixture("ubuntu"), "--user=servea",
                "--output-dir=" + tmp,
            ])
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertTrue(
                os.path.isfile(os.path.join(tmp, "servea-guard.service"))
            )


class ErrorTests(unittest.TestCase):
    def test_unsupported_distro(self):
        proc = run_prep([
            "--mode", "easy", "--dry-run",
            "--os-release", fixture("unsupported"), "--user", "servea",
        ])
        self.assertEqual(proc.returncode, 2)
        self.assertIn("unsupported distribution", proc.stderr)

    def test_missing_os_release(self):
        proc = run_prep([
            "--mode", "easy", "--dry-run",
            "--os-release", os.path.join(FIXTURES, "does-not-exist"),
            "--user", "servea",
        ])
        self.assertEqual(proc.returncode, 2)
        self.assertIn("cannot read os-release", proc.stderr)

    def test_invalid_mode(self):
        proc = run_prep(["--mode", "turbo", "--dry-run"])
        self.assertEqual(proc.returncode, 2)
        self.assertIn("--mode must be", proc.stderr)

    def test_invalid_runtime(self):
        proc = run_prep([
            "--mode", "easy", "--dry-run", "--runtime", "lxc",
            "--os-release", fixture("debian"),
        ])
        self.assertEqual(proc.returncode, 2)
        self.assertIn("--runtime must be", proc.stderr)

    def test_invalid_user(self):
        proc = run_prep([
            "--mode", "easy", "--dry-run", "--user", "bad user",
            "--os-release", fixture("debian"),
        ])
        self.assertEqual(proc.returncode, 2)
        self.assertIn("invalid user name", proc.stderr)

    def test_unknown_option(self):
        proc = run_prep(["--bogus", "--dry-run"])
        self.assertEqual(proc.returncode, 2)
        self.assertIn("unknown option", proc.stderr)

    @unittest.skipIf(os.geteuid() == 0, "running as root")
    def test_non_root_without_dry_run_fails(self):
        proc = run_prep([
            "--mode", "easy", "--os-release", fixture("debian"),
            "--user", "servea",
        ])
        self.assertEqual(proc.returncode, 2)
        self.assertIn("must run as root", proc.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
