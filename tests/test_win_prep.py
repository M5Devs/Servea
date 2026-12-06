#!/usr/bin/env python3
"""Tests for the Windows bootstrapper and the .wslconfig helper.

PowerShell itself is optional: when pwsh is unavailable the script structure
and the Python reference implementation are still validated.
"""

import importlib.util
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WIN_DIR = os.path.join(ROOT, "win-bootstrap")
PS1 = os.path.join(WIN_DIR, "servea-win-prep.ps1")
HELPER = os.path.join(WIN_DIR, "wslconfig.py")
CTT_PRESET = os.path.join(WIN_DIR, "ctt-server-preset.json")
PWSH = shutil.which("pwsh")


def load_helper():
    spec = importlib.util.spec_from_file_location("servea_wslconfig", HELPER)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


wslconfig = load_helper()


class WslConfigHelperTests(unittest.TestCase):
    def test_render_defaults(self):
        content = wslconfig.render(4, 2)
        self.assertEqual(
            content,
            "[wsl2]\nmemory=4GB\nprocessors=2\nswap=0\n",
        )
        self.assertNotIn("swap=0GB", content)

    def test_render_custom_swap(self):
        content = wslconfig.render(8, 4, 2)
        self.assertIn("memory=8GB", content)
        self.assertIn("processors=4", content)
        self.assertIn("swap=2GB", content)

    def test_merge_preserves_other_sections(self):
        existing = (
            "[interop]\n"
            "enabled=true\n"
            "\n"
            "[wsl2]\n"
            "localhostForwarding=true\n"
        )
        content = wslconfig.merge(existing, 4, 2)
        self.assertIn("[interop]", content)
        self.assertIn("enabled=true", content)
        self.assertIn("localhostForwarding=true", content)
        self.assertIn("memory=4GB", content)
        self.assertIn("processors=2", content)
        self.assertIn("swap=0", content)

    def test_merge_replaces_managed_values(self):
        existing = (
            "[wsl2]\n"
            "memory=99GB\n"
            "processors=99\n"
            "swap=99GB\n"
            "localhostForwarding=true\n"
        )
        content = wslconfig.merge(existing, 4, 2, 0)
        self.assertIn("memory=4GB", content)
        self.assertIn("processors=2", content)
        self.assertIn("swap=0", content)
        self.assertNotIn("99GB", content)
        self.assertNotIn("processors=99", content)
        self.assertEqual(content.count("memory="), 1)
        self.assertEqual(content.count("processors="), 1)
        self.assertEqual(content.count("swap="), 1)

    def test_merge_is_idempotent(self):
        existing = "[wsl2]\nlocalhostForwarding=true\n"
        once = wslconfig.merge(existing, 4, 2, 0)
        twice = wslconfig.merge(once, 4, 2, 0)
        self.assertEqual(once, twice)

    def test_merge_handles_crlf(self):
        existing = "[wsl2]\r\nmemory=1GB\r\nlocalhostForwarding=true\r\n"
        content = wslconfig.merge(existing, 4, 2)
        self.assertNotIn("\r", content)
        self.assertIn("memory=4GB", content)
        self.assertIn("localhostForwarding=true", content)

    def test_merge_creates_missing_section(self):
        existing = "[experimental]\nautoMemoryReclaim=gradual\n"
        content = wslconfig.merge(existing, 4, 2)
        self.assertIn("[experimental]", content)
        self.assertIn("autoMemoryReclaim=gradual", content)
        self.assertIn("[wsl2]", content)
        self.assertTrue(content.rstrip().endswith("swap=0"))

    def test_merge_empty_matches_render(self):
        self.assertEqual(wslconfig.merge("", 4, 2), wslconfig.render(4, 2))

    def test_cli_writes_output(self):
        with tempfile.TemporaryDirectory() as tmp:
            output = os.path.join(tmp, "config")
            proc = subprocess.run(
                [sys.executable, HELPER, "--memory-gb", "4",
                 "--processors", "2", "--output", output],
                capture_output=True, text=True,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            with open(output, encoding="ascii") as handle:
                content = handle.read()
            self.assertEqual(content, proc.stdout.replace("\r\n", "\n"))
            self.assertIn("memory=4GB", content)

    def test_cli_dry_run_does_not_write(self):
        with tempfile.TemporaryDirectory() as tmp:
            output = os.path.join(tmp, "config")
            proc = subprocess.run(
                [sys.executable, HELPER, "--memory-gb", "4",
                 "--processors", "2", "--output", output, "--dry-run"],
                capture_output=True, text=True,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertFalse(os.path.exists(output))
            self.assertIn("memory=4GB", proc.stdout)

    def test_cli_rejects_bad_values(self):
        proc = subprocess.run(
            [sys.executable, HELPER, "--memory-gb", "0",
             "--processors", "2"],
            capture_output=True, text=True,
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("--memory-gb", proc.stderr)


class CTTPresetTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(CTT_PRESET, encoding="utf-8") as handle:
            cls.preset = json.load(handle)

    def test_top_level_shape(self):
        self.assertEqual(self.preset["name"], "servea-server")
        self.assertIn("description", self.preset)
        self.assertIsInstance(self.preset["WPFTweaks"], list)
        for key in (
            "WPFTweaksTelemetry",
            "WPFTweaksHiber",
            "WPFTweaksStorage",
            "WPFTweaksDisableSearchIndexing",
            "WPFTweaksDisableBGapps",
        ):
            self.assertIn(key, self.preset["WPFTweaks"])

    def test_fallback_covers_server_tweaks(self):
        fallback = self.preset["fallback"]
        for service in ("DiagTrack", "WSearch", "XblAuthManager"):
            self.assertIn(service, fallback["services"])
        registry = json.dumps(fallback["registry"])
        for token in (
            "GameDVR",
            "OneDrive",
            "BackgroundAccessApplications",
            "StoragePolicy",
            "AllowTelemetry",
            "NoAutoRebootWithLoggedOnUsers",
        ):
            self.assertIn(token, registry)
        self.assertIn(["/hibernate", "off"], fallback["powercfg"])

    def test_extras_cover_online_ctt_gaps(self):
        extras = self.preset["extras"]
        self.assertIn("XblAuthManager", extras["services"])
        registry = json.dumps(extras["registry"])
        for token in ("GameDVR", "OneDrive", "NoAutoRebootWithLoggedOnUsers"):
            self.assertIn(token, registry)

    def test_no_destructive_or_personal_paths(self):
        text = json.dumps(self.preset).lower()
        for token in ("remove-item", "rm -rf", "format ", "del ",
                      "c:\\\\users"):
            self.assertNotIn(token, text)


class PowerShellStructureTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PS1, encoding="utf-8") as handle:
            cls.text = handle.read()

    def test_required_parameters(self):
        for token in ("[CmdletBinding()]", "param(", "$MemoryGB",
                      "$Processors", "$SwapGB", "$Distro", "$HostRamGB",
                      "$HostCores", "$Debloat", "$UseCTT", "$DryRun"):
            self.assertIn(token, self.text)
        self.assertRegex(self.text, r"ValidateSet\(\s*'Easy'\s*,\s*'Advanced'\s*\)")
        self.assertRegex(
            self.text,
            r"ValidateSet\(\s*'auto'\s*,\s*'Debian'\s*,\s*'Alpine'\s*,\s*'Ubuntu'\s*\)",
        )

    def test_required_actions(self):
        for token in ("wsl --status", "VirtualMachinePlatform", "powercfg",
                      "Checkpoint-Computer", "AllowTelemetry",
                      "NoAutoRebootWithLoggedOnUsers", ".wslconfig",
                      "Set-Content", "memory=", "processors=", "swap=",
                      "Win32_ComputerSystem", "Win32_Processor"):
            self.assertIn(token, self.text)

    def test_auto_distro_logic(self):
        for token in ("Resolve-Distro", "auto-selected WSL distro",
                      "using explicit WSL distro", "HostRamGB", "HostCores"):
            self.assertIn(token, self.text)

    def test_ctt_integration(self):
        for token in ("https://christitus.com/win", "ctt-server-preset.json",
                      "Invoke-WebRequest", "-Config", "WPFTweaks",
                      "Invoke-CTT", "Invoke-FallbackTweaks",
                      "Checkpoint-Computer"):
            self.assertIn(token, self.text)

    def test_debloat_checkpoint_comes_first(self):
        checkpoint = self.text.index("Checkpoint-Computer")
        telemetry = self.text.index("AllowTelemetry")
        hibernate = self.text.index("/hibernate")
        self.assertLess(checkpoint, telemetry)
        self.assertLess(checkpoint, hibernate)

    def test_advanced_mode_prompts(self):
        self.assertIn("advanced mode plan", self.text)
        self.assertIn("Read-Host", self.text)

    def test_dry_run_is_honored(self):
        self.assertIn("if ($DryRun)", self.text)
        self.assertIn("[dry-run]", self.text)

    def test_does_not_delete_user_files(self):
        self.assertNotIn("Remove-Item", self.text)


@unittest.skipUnless(PWSH, "pwsh is not installed")
class PowerShellExecutionTests(unittest.TestCase):
    def run_ps(self, *args):
        return subprocess.run(
            [PWSH, "-NoProfile", "-File", PS1] + list(args),
            capture_output=True,
            text=True,
            timeout=60,
            cwd=ROOT,
        )

    def test_script_parses(self):
        escaped = PS1.replace("'", "''")
        code = (
            "$tokens = $null; $errors = $null; "
            f"[System.Management.Automation.Language.Parser]::ParseFile('{escaped}', [ref]$tokens, [ref]$errors) | Out-Null; "
            "if ($errors.Count -gt 0) { $errors | ForEach-Object { Write-Error $_ }; exit 1 }"
        )
        proc = subprocess.run(
            [PWSH, "-NoProfile", "-Command", code],
            capture_output=True, text=True, timeout=60,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)

    def test_dry_run_easy(self):
        with tempfile.TemporaryDirectory() as tmp:
            config = os.path.join(tmp, ".wslconfig")
            proc = self.run_ps(
                "-Mode", "Easy", "-MemoryGB", "4", "-Processors", "2",
                "-Distro", "Debian", "-DryRun", "-WslConfigPath", config,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn("memory=4GB", proc.stdout)
            self.assertIn("processors=2", proc.stdout)
            self.assertIn("swap=0", proc.stdout)
            self.assertIn("[dry-run]", proc.stdout)
            self.assertIn("powercfg /change standby-timeout-ac 0", proc.stdout)
            self.assertIn("wsl --status", proc.stdout)
            self.assertIn("wsl --update", proc.stdout)
            self.assertFalse(os.path.exists(config))

    def test_dry_run_debloat(self):
        with tempfile.TemporaryDirectory() as tmp:
            config = os.path.join(tmp, ".wslconfig")
            proc = self.run_ps(
                "-Mode", "Easy", "-MemoryGB", "4", "-Processors", "2",
                "-Debloat", "-DryRun", "-WslConfigPath", config,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn("Checkpoint-Computer", proc.stdout)
            self.assertIn("AllowTelemetry", proc.stdout)
            self.assertIn("hibernate off", proc.stdout)
            self.assertIn("NoAutoRebootWithLoggedOnUsers", proc.stdout)
            self.assertLess(
                proc.stdout.index("Checkpoint-Computer"),
                proc.stdout.index("AllowTelemetry"),
            )

    def test_auto_distro_small_host(self):
        with tempfile.TemporaryDirectory() as tmp:
            config = os.path.join(tmp, ".wslconfig")
            proc = self.run_ps(
                "-Mode", "Easy", "-Distro", "auto", "-HostRamGB", "8",
                "-HostCores", "8", "-MemoryGB", "4", "-Processors", "2",
                "-DryRun", "-WslConfigPath", config,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn("host RAM: 8 GB (override)", proc.stdout)
            self.assertIn("host cores: 8 (override)", proc.stdout)
            self.assertIn("auto-selected WSL distro: Alpine", proc.stdout)
            self.assertFalse(os.path.exists(config))

    def test_auto_distro_large_host(self):
        with tempfile.TemporaryDirectory() as tmp:
            config = os.path.join(tmp, ".wslconfig")
            proc = self.run_ps(
                "-Mode", "Easy", "-Distro", "auto", "-HostRamGB", "16",
                "-HostCores", "8", "-MemoryGB", "4", "-Processors", "2",
                "-DryRun", "-WslConfigPath", config,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn("auto-selected WSL distro: Debian", proc.stdout)

    def test_auto_distro_low_cores(self):
        with tempfile.TemporaryDirectory() as tmp:
            config = os.path.join(tmp, ".wslconfig")
            proc = self.run_ps(
                "-Mode", "Easy", "-Distro", "auto", "-HostRamGB", "16",
                "-HostCores", "4", "-MemoryGB", "4", "-Processors", "2",
                "-DryRun", "-WslConfigPath", config,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn("auto-selected WSL distro: Alpine", proc.stdout)

    def test_explicit_distro_override(self):
        with tempfile.TemporaryDirectory() as tmp:
            config = os.path.join(tmp, ".wslconfig")
            proc = self.run_ps(
                "-Mode", "Easy", "-Distro", "Ubuntu", "-HostRamGB", "4",
                "-HostCores", "2", "-MemoryGB", "4", "-Processors", "2",
                "-DryRun", "-WslConfigPath", config,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn("using explicit WSL distro: Ubuntu", proc.stdout)
            self.assertNotIn("auto-selected WSL distro", proc.stdout)

    def test_dry_run_debloat_ctt(self):
        with tempfile.TemporaryDirectory() as tmp:
            config = os.path.join(tmp, ".wslconfig")
            proc = self.run_ps(
                "-Mode", "Easy", "-HostRamGB", "16", "-HostCores", "8",
                "-MemoryGB", "4", "-Processors", "2", "-Debloat",
                "-DryRun", "-WslConfigPath", config,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            for token in (
                "https://christitus.com/win",
                "ctt-server-preset.json",
                "-Config",
                "GameDVR",
                "Xbox",
                "OneDrive",
                "Background",
                "StoragePolicy",
                "WSearch",
                "AllowTelemetry",
                "hibernate off",
            ):
                self.assertIn(token, proc.stdout)

    def test_dry_run_debloat_without_ctt(self):
        with tempfile.TemporaryDirectory() as tmp:
            config = os.path.join(tmp, ".wslconfig")
            proc = self.run_ps(
                "-Mode", "Easy", "-HostRamGB", "16", "-HostCores", "8",
                "-MemoryGB", "4", "-Processors", "2", "-Debloat",
                "-UseCTT:$false", "-DryRun", "-WslConfigPath", config,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertNotIn("christitus.com/win", proc.stdout)
            self.assertIn("AllowTelemetry", proc.stdout)
            self.assertIn("hibernate off", proc.stdout)

    def test_dry_run_advanced(self):
        with tempfile.TemporaryDirectory() as tmp:
            config = os.path.join(tmp, ".wslconfig")
            proc = self.run_ps(
                "-Mode", "Advanced", "-MemoryGB", "6", "-Processors", "3",
                "-SwapGB", "2", "-Distro", "Alpine", "-DryRun",
                "-WslConfigPath", config,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn("advanced mode plan", proc.stdout)
            self.assertIn("distro: Alpine", proc.stdout)
            self.assertIn("swap=2GB", proc.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
