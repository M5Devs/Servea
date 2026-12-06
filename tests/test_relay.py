#!/usr/bin/env python3
"""Integration tests for the DigitalOcean relay generator."""

import os
import shutil
import stat
import subprocess
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RELAY = os.path.join(ROOT, "relay", "servea-relay.sh")
SH = shutil.which("sh") or "/bin/sh"

KEY1 = "yAnz5TF+lXXJte14tji3zlMNq+hd2rYUIgJBgB3fBmk="
KEY2 = "zAnz5TF+lXXJte14tji3zlMNq+hd2rYUIgJBgB3fBmk="


def run_relay(*args, timeout=30):
    return subprocess.run(
        [SH, RELAY, *args],
        capture_output=True,
        text=True,
        timeout=timeout,
    )


def generate(tmp, *extra):
    proc = run_relay("--dry-run", "--output-dir", tmp, *extra)
    if proc.returncode != 0:
        raise AssertionError(proc.stderr or proc.stdout)
    return proc


def mode(path):
    return stat.S_IMODE(os.stat(path).st_mode)


def read(path):
    with open(path, encoding="utf-8") as handle:
        return handle.read()


class RelaySyntaxTests(unittest.TestCase):
    def test_main_script_syntax(self):
        proc = subprocess.run([SH, "-n", RELAY], capture_output=True, text=True)
        self.assertEqual(proc.returncode, 0, proc.stderr)

    def test_help(self):
        proc = run_relay("--help")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        for flag in ("--dry-run", "--output-dir", "--domain", "--subnet"):
            self.assertIn(flag, proc.stdout)

    def test_unknown_option(self):
        proc = run_relay("--bogus", "--dry-run")
        self.assertEqual(proc.returncode, 2)
        self.assertIn("unknown option", proc.stderr)


class RelayBundleTests(unittest.TestCase):
    def test_bundle_contents_and_modes(self):
        with tempfile.TemporaryDirectory() as tmp:
            generate(tmp, "--domain", "example.com")
            wg = os.path.join(tmp, "wg0.conf")
            add_peer = os.path.join(tmp, "add-peer")
            remove_peer = os.path.join(tmp, "remove-peer")
            caddy = os.path.join(tmp, "Caddyfile")
            firewall = os.path.join(tmp, "servea-relay-fw.sh")
            for path in (wg, add_peer, remove_peer, caddy, firewall):
                self.assertTrue(os.path.isfile(path), path)
            self.assertEqual(mode(wg), 0o600)
            self.assertEqual(mode(add_peer), 0o755)
            self.assertEqual(mode(remove_peer), 0o755)
            self.assertEqual(mode(caddy), 0o644)
            self.assertEqual(mode(firewall), 0o755)
            self.assertEqual(mode(os.path.join(tmp, "peers")), 0o700)

            wg_text = read(wg)
            self.assertIn("[Interface]", wg_text)
            self.assertIn("Address = 10.66.0.1/24", wg_text)
            self.assertIn("ListenPort = 51820", wg_text)
            self.assertIn("PrivateKey =", wg_text)

            caddy_text = read(caddy)
            self.assertIn("*.example.com", caddy_text)
            self.assertIn("encode zstd gzip", caddy_text)
            self.assertIn('Cache-Control "public, max-age=31536000, immutable"',
                          caddy_text)
            self.assertIn("rate_limit", caddy_text)
            self.assertIn("reverse_proxy 10.66.0.1:8080", caddy_text)
            self.assertIn("tls {", caddy_text)

            firewall_text = read(firewall)
            for port in ("25", "465", "587", "3333", "4444", "5555",
                         "7777", "14444"):
                self.assertIn(port, firewall_text)
            self.assertIn("nft", firewall_text)
            self.assertIn("ufw", firewall_text)
            self.assertIn("reject with tcp reset", firewall_text)

            for script in (add_peer, remove_peer, firewall):
                proc = subprocess.run([SH, "-n", script],
                                      capture_output=True, text=True)
                self.assertEqual(proc.returncode, 0, proc.stderr)

    def test_default_domain(self):
        with tempfile.TemporaryDirectory() as tmp:
            generate(tmp)
            self.assertIn("*.servea.net", read(os.path.join(tmp, "Caddyfile")))

    def test_allow_smtp_submission(self):
        with tempfile.TemporaryDirectory() as tmp:
            generate(tmp, "--allow-smtp-submission")
            text = read(os.path.join(tmp, "servea-relay-fw.sh"))
            self.assertIn("25", text)
            self.assertNotIn("465", text)
            self.assertNotIn("587", text)
            self.assertIn("3333", text)

    def test_custom_subnet(self):
        with tempfile.TemporaryDirectory() as tmp:
            generate(tmp, "--subnet", "10.77.0.0/24")
            wg = read(os.path.join(tmp, "wg0.conf"))
            self.assertIn("Address = 10.77.0.1/24", wg)
            proc = subprocess.run(
                [os.path.join(tmp, "add-peer"), "alice", KEY1],
                capture_output=True, text=True,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn("10.77.0.2", read(os.path.join(tmp, "wg0.conf")))

    def test_dry_run_without_output_dir_prints(self):
        proc = run_relay("--dry-run", "--domain", "servea.net")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("==== wg0.conf ====", proc.stdout)
        self.assertIn("[Interface]", proc.stdout)
        self.assertIn("==== Caddyfile ====", proc.stdout)
        self.assertIn("*.servea.net", proc.stdout)
        self.assertIn("==== servea-relay-fw.sh ====", proc.stdout)
        self.assertIn("3333", proc.stdout)

    def test_existing_config_requires_force(self):
        with tempfile.TemporaryDirectory() as tmp:
            generate(tmp)
            again = run_relay("--dry-run", "--output-dir", tmp)
            self.assertEqual(again.returncode, 2)
            self.assertIn("--force", again.stderr)
            forced = run_relay("--dry-run", "--output-dir", tmp, "--force")
            self.assertEqual(forced.returncode, 0, forced.stderr)


class RelayPeerTests(unittest.TestCase):
    def test_peer_allocation_and_removal(self):
        with tempfile.TemporaryDirectory() as tmp:
            generate(tmp)
            add_peer = os.path.join(tmp, "add-peer")
            remove_peer = os.path.join(tmp, "remove-peer")
            wg = os.path.join(tmp, "wg0.conf")

            first = subprocess.run([add_peer, "alice", KEY1],
                                   capture_output=True, text=True)
            self.assertEqual(first.returncode, 0, first.stderr)
            second = subprocess.run([add_peer, "bob", KEY2],
                                    capture_output=True, text=True)
            self.assertEqual(second.returncode, 0, second.stderr)
            text = read(wg)
            self.assertIn("AllowedIPs = 10.66.0.2/32", text)
            self.assertIn("AllowedIPs = 10.66.0.3/32", text)
            self.assertIn("# Name = alice", text)
            self.assertIn("# Name = bob", text)

            duplicate = subprocess.run([add_peer, "alice", KEY1],
                                       capture_output=True, text=True)
            self.assertEqual(duplicate.returncode, 2)
            bad_name = subprocess.run([add_peer, "bad name", KEY1],
                                      capture_output=True, text=True)
            self.assertEqual(bad_name.returncode, 2)
            bad_key = subprocess.run([add_peer, "carol", "not-a-key"],
                                     capture_output=True, text=True)
            self.assertEqual(bad_key.returncode, 2)

            removed = subprocess.run([remove_peer, "alice"],
                                     capture_output=True, text=True)
            self.assertEqual(removed.returncode, 0, removed.stderr)
            text = read(wg)
            self.assertNotIn("# Name = alice", text)
            self.assertIn("# Name = bob", text)
            self.assertIn("AllowedIPs = 10.66.0.3/32", text)


class RelayValidationTests(unittest.TestCase):
    def test_invalid_domain(self):
        for domain in ("bad domain", ".example.com", "example..com"):
            proc = run_relay("--dry-run", "--domain", domain)
            self.assertEqual(proc.returncode, 2, domain)

    def test_invalid_subnet(self):
        for subnet in ("10.66.0.0/16", "10.66.0.5/24", "10.66.0/24",
                       "not-a-subnet/24"):
            proc = run_relay("--dry-run", "--subnet", subnet)
            self.assertEqual(proc.returncode, 2, subnet)


if __name__ == "__main__":
    unittest.main(verbosity=2)
