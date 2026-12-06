#!/usr/bin/env python3
"""Integration tests for servea-claim one-time handover tokens."""

import base64
import http.server
import json
import os
import stat
import struct
import subprocess
import tempfile
import threading
import time
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CLAIM = os.path.join(ROOT, "toolkit", "claim", "servea-claim")


def ed25519_key(seed=1, comment="test@servea"):
    blob = (
        struct.pack(">I", 11)
        + b"ssh-ed25519"
        + struct.pack(">I", 32)
        + bytes([seed]) * 32
    )
    return "ssh-ed25519 " + base64.b64encode(blob).decode() + " " + comment


def rsa_key():
    def mpint(value):
        return struct.pack(">I", len(value)) + value

    blob = (
        struct.pack(">I", 7)
        + b"ssh-rsa"
        + mpint(b"\x01\x00\x01")
        + mpint(b"\x7f" * 128)
    )
    return "ssh-rsa " + base64.b64encode(blob).decode() + " rsa@servea"


KEY = ed25519_key()
KEY2 = ed25519_key(2, "second@servea")
RSA = rsa_key()


def run_claim(*args, timeout=30):
    return subprocess.run(
        [CLAIM, *args],
        capture_output=True,
        text=True,
        timeout=timeout,
    )


def issue(state_dir, ttl=60, sandbox="sb-1"):
    proc = run_claim(
        "issue", "--sandbox-id", sandbox, "--ttl-sec", str(ttl),
        "--state-dir", state_dir, "--json",
    )
    if proc.returncode != 0:
        raise AssertionError(proc.stderr or proc.stdout)
    return json.loads(proc.stdout)


def redeem(state_dir, token, auth_keys, *extra, owner="alice"):
    return run_claim(
        "redeem", "--token", token, "--owner", owner,
        "--auth-keys", auth_keys, "--state-dir", state_dir,
        "--json", *extra,
    )


class ClaimIssueTests(unittest.TestCase):
    def test_issue_json_schema_and_state(self):
        with tempfile.TemporaryDirectory() as tmp:
            state_dir = os.path.join(tmp, "state")
            data = issue(state_dir)
            self.assertEqual(data["schema"], "servea.claim.v1")
            self.assertEqual(data["command"], "issue")
            self.assertEqual(data["sandbox_id"], "sb-1")
            self.assertEqual(data["ttl_sec"], 60)
            self.assertGreater(data["expires_at"], int(time.time()))
            self.assertRegex(data["token"], r"^[A-Za-z0-9_-]{43}$")
            self.assertRegex(data["token_sha256"], r"^[0-9a-f]{64}$")

            state_file = data["state_file"]
            self.assertTrue(os.path.isfile(state_file))
            self.assertEqual(stat.S_IMODE(os.stat(state_dir).st_mode), 0o700)
            self.assertEqual(stat.S_IMODE(os.stat(state_file).st_mode), 0o600)
            with open(state_file, encoding="utf-8") as handle:
                content = handle.read()
            self.assertNotIn(data["token"], content)
            self.assertIn("schema=servea.claim.v1", content)
            self.assertIn("sandbox_id=sb-1", content)
            self.assertIn("expires_at=", content)

    def test_issue_human_output(self):
        with tempfile.TemporaryDirectory() as tmp:
            proc = run_claim(
                "issue", "--sandbox-id", "sb-2", "--ttl-sec", "30",
                "--state-dir", os.path.join(tmp, "state"),
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn("token:", proc.stdout)
            self.assertNotIn('"schema"', proc.stdout)

    def test_issue_bad_arguments(self):
        with tempfile.TemporaryDirectory() as tmp:
            state_dir = os.path.join(tmp, "state")
            cases = [
                ("issue", "--sandbox-id", "sb", "--ttl-sec", "60"),
                ("issue", "--sandbox-id", "sb", "--ttl-sec", "0",
                 "--state-dir", state_dir),
                ("issue", "--sandbox-id", "bad id", "--ttl-sec", "60",
                 "--state-dir", state_dir),
                ("issue", "--sandbox-id", "sb", "--ttl-sec", "60",
                 "--state-dir", state_dir, "--bogus"),
            ]
            for args in cases:
                proc = run_claim(*args)
                self.assertEqual(proc.returncode, 1, args)

    def test_help_and_version(self):
        help_proc = run_claim("--help")
        self.assertEqual(help_proc.returncode, 0)
        self.assertIn("Usage:", help_proc.stdout)
        version_proc = run_claim("--version")
        self.assertEqual(version_proc.returncode, 0)
        self.assertIn("servea-claim", version_proc.stdout)


class ClaimRedeemTests(unittest.TestCase):
    def test_redeem_success_and_burn(self):
        with tempfile.TemporaryDirectory() as tmp:
            state_dir = os.path.join(tmp, "state")
            auth_keys = os.path.join(tmp, "home", ".ssh", "authorized_keys")
            data = issue(state_dir)
            proc = redeem(state_dir, data["token"], auth_keys,
                          "--ssh-key", KEY)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            redeemed = json.loads(proc.stdout)
            self.assertEqual(redeemed["schema"], "servea.claim.v1")
            self.assertEqual(redeemed["command"], "redeem")
            self.assertEqual(redeemed["sandbox_id"], "sb-1")
            self.assertEqual(redeemed["owner"], "alice")
            self.assertEqual(redeemed["keys_added"], 1)

            self.assertEqual(stat.S_IMODE(os.stat(auth_keys).st_mode), 0o600)
            self.assertEqual(
                stat.S_IMODE(os.stat(os.path.dirname(auth_keys)).st_mode),
                0o700,
            )
            with open(auth_keys, encoding="utf-8") as handle:
                content = handle.read()
            self.assertIn(KEY, content)
            self.assertEqual(content.count("\n"), 1)

            second = redeem(state_dir, data["token"], auth_keys,
                            "--ssh-key", KEY)
            self.assertEqual(second.returncode, 2)
            error = json.loads(second.stdout)
            self.assertFalse(error["ok"])
            self.assertEqual(error["error"], "token_burned")

    def test_expired_token(self):
        with tempfile.TemporaryDirectory() as tmp:
            state_dir = os.path.join(tmp, "state")
            auth_keys = os.path.join(tmp, "home", ".ssh", "authorized_keys")
            data = issue(state_dir, ttl=1)
            time.sleep(1.2)
            proc = redeem(state_dir, data["token"], auth_keys,
                          "--ssh-key", KEY)
            self.assertEqual(proc.returncode, 2)
            self.assertEqual(json.loads(proc.stdout)["error"], "token_expired")

    def test_bad_key_does_not_burn(self):
        with tempfile.TemporaryDirectory() as tmp:
            state_dir = os.path.join(tmp, "state")
            auth_keys = os.path.join(tmp, "home", ".ssh", "authorized_keys")
            data = issue(state_dir)
            bad = redeem(state_dir, data["token"], auth_keys,
                         "--ssh-key", "not-a-key")
            self.assertEqual(bad.returncode, 1)
            self.assertEqual(json.loads(bad.stdout)["error"], "invalid_ssh_key")
            good = redeem(state_dir, data["token"], auth_keys,
                          "--ssh-key", KEY)
            self.assertEqual(good.returncode, 0, good.stderr)

    def test_invalid_and_unknown_tokens(self):
        with tempfile.TemporaryDirectory() as tmp:
            state_dir = os.path.join(tmp, "state")
            auth_keys = os.path.join(tmp, "home", ".ssh", "authorized_keys")
            invalid = redeem(state_dir, "short", auth_keys, "--ssh-key", KEY)
            self.assertEqual(invalid.returncode, 2)
            self.assertEqual(json.loads(invalid.stdout)["error"], "invalid_token")
            unknown = redeem(state_dir, "A" * 43, auth_keys, "--ssh-key", KEY)
            self.assertEqual(unknown.returncode, 2)
            self.assertEqual(json.loads(unknown.stdout)["error"], "unknown_token")

    def test_github_keys_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            state_dir = os.path.join(tmp, "state")
            auth_keys = os.path.join(tmp, "home", ".ssh", "authorized_keys")
            keys_file = os.path.join(tmp, "github.keys")
            with open(keys_file, "w", encoding="utf-8") as handle:
                handle.write(KEY + "\n" + RSA + "\n")
            data = issue(state_dir)
            proc = redeem(
                state_dir, data["token"], auth_keys,
                "--github-user", "alice",
                "--github-keys-file", keys_file,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertEqual(json.loads(proc.stdout)["keys_added"], 2)
            with open(auth_keys, encoding="utf-8") as handle:
                content = handle.read()
            self.assertIn(KEY, content)
            self.assertIn(RSA, content)

    def test_github_keys_file_url(self):
        with tempfile.TemporaryDirectory() as tmp:
            state_dir = os.path.join(tmp, "state")
            auth_keys = os.path.join(tmp, "home", ".ssh", "authorized_keys")
            keys_file = os.path.join(tmp, "github.keys")
            with open(keys_file, "w", encoding="utf-8") as handle:
                handle.write(KEY + "\n")
            data = issue(state_dir)
            proc = redeem(
                state_dir, data["token"], auth_keys,
                "--github-user", "alice",
                "--github-keys-url", "file://" + keys_file,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertEqual(json.loads(proc.stdout)["keys_added"], 1)

    def test_github_keys_http_mock(self):
        class Handler(http.server.BaseHTTPRequestHandler):
            body = (KEY + "\n").encode("utf-8")

            def do_GET(self):
                self.send_response(200)
                self.send_header("Content-Length", str(len(self.body)))
                self.end_headers()
                self.wfile.write(self.body)

            def log_message(self, fmt, *args):
                pass

        server = http.server.HTTPServer(("127.0.0.1", 0), Handler)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            with tempfile.TemporaryDirectory() as tmp:
                state_dir = os.path.join(tmp, "state")
                auth_keys = os.path.join(tmp, "home", ".ssh", "authorized_keys")
                data = issue(state_dir)
                url = "http://127.0.0.1:%d/keys" % server.server_port
                proc = redeem(
                    state_dir, data["token"], auth_keys,
                    "--github-user", "alice", "--github-keys-url", url,
                )
                self.assertEqual(proc.returncode, 0, proc.stderr)
                self.assertEqual(json.loads(proc.stdout)["keys_added"], 1)
        finally:
            server.shutdown()
            server.server_close()
            thread.join(timeout=5)

    def test_github_user_default_url_uses_curl(self):
        with tempfile.TemporaryDirectory() as tmp:
            state_dir = os.path.join(tmp, "state")
            auth_keys = os.path.join(tmp, "home", ".ssh", "authorized_keys")
            fake_bin = os.path.join(tmp, "bin")
            os.makedirs(fake_bin)
            fake_curl = os.path.join(fake_bin, "curl")
            with open(fake_curl, "w", encoding="utf-8") as handle:
                handle.write("#!/bin/sh\nprintf '%s\\n' '" + KEY + "'\n")
            os.chmod(fake_curl, 0o755)
            data = issue(state_dir)
            env = dict(os.environ)
            env["PATH"] = fake_bin + os.pathsep + env.get("PATH", "")
            proc = subprocess.run(
                [CLAIM, "redeem", "--token", data["token"],
                 "--owner", "alice", "--auth-keys", auth_keys,
                 "--state-dir", state_dir, "--json",
                 "--github-user", "alice"],
                capture_output=True, text=True, timeout=30, env=env,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertEqual(json.loads(proc.stdout)["keys_added"], 1)

    def test_github_user_missing_curl_fails_without_burning(self):
        with tempfile.TemporaryDirectory() as tmp:
            state_dir = os.path.join(tmp, "state")
            auth_keys = os.path.join(tmp, "home", ".ssh", "authorized_keys")
            empty_bin = os.path.join(tmp, "empty")
            os.makedirs(empty_bin)
            data = issue(state_dir)
            env = dict(os.environ)
            env["PATH"] = empty_bin
            proc = subprocess.run(
                [CLAIM, "redeem", "--token", data["token"],
                 "--owner", "alice", "--auth-keys", auth_keys,
                 "--state-dir", state_dir, "--json",
                 "--github-user", "alice"],
                capture_output=True, text=True, timeout=30, env=env,
            )
            self.assertEqual(proc.returncode, 1)
            self.assertEqual(json.loads(proc.stdout)["error"],
                             "github_keys_failed")
            good = redeem(state_dir, data["token"], auth_keys,
                          "--ssh-key", KEY)
            self.assertEqual(good.returncode, 0, good.stderr)

    def test_duplicate_key_is_not_appended(self):
        with tempfile.TemporaryDirectory() as tmp:
            state_dir = os.path.join(tmp, "state")
            auth_keys = os.path.join(tmp, "home", ".ssh", "authorized_keys")
            first = issue(state_dir, sandbox="sb-a")
            self.assertEqual(
                redeem(state_dir, first["token"], auth_keys,
                       "--ssh-key", KEY).returncode,
                0,
            )
            second = issue(state_dir, sandbox="sb-b")
            proc = redeem(state_dir, second["token"], auth_keys,
                          "--ssh-key", KEY)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertEqual(json.loads(proc.stdout)["keys_added"], 0)
            with open(auth_keys, encoding="utf-8") as handle:
                lines = [line for line in handle.read().splitlines() if line]
            self.assertEqual(len(lines), 1)

    def test_concurrent_redeem_burns_once(self):
        with tempfile.TemporaryDirectory() as tmp:
            state_dir = os.path.join(tmp, "state")
            auth_keys = os.path.join(tmp, "home", ".ssh", "authorized_keys")
            data = issue(state_dir)
            args = [
                CLAIM, "redeem", "--token", data["token"],
                "--owner", "alice", "--auth-keys", auth_keys,
                "--state-dir", state_dir, "--json", "--ssh-key", KEY,
            ]
            first = subprocess.Popen(
                args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True
            )
            second = subprocess.Popen(
                args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True
            )
            out_first, _ = first.communicate(timeout=30)
            out_second, _ = second.communicate(timeout=30)
            self.assertEqual(sorted([first.returncode, second.returncode]),
                             [0, 2])
            winner = out_first if first.returncode == 0 else out_second
            self.assertEqual(json.loads(winner)["keys_added"], 1)
            with open(auth_keys, encoding="utf-8") as handle:
                lines = [line for line in handle.read().splitlines() if line]
            self.assertEqual(len(lines), 1)

    def test_shared_tmp_auth_keys_is_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            state_dir = os.path.join(tmp, "state")
            data = issue(state_dir)
            proc = redeem(
                state_dir, data["token"], "/tmp/authorized_keys",
                "--ssh-key", KEY,
            )
            self.assertEqual(proc.returncode, 1)
            self.assertEqual(json.loads(proc.stdout)["error"],
                             "auth_keys_failed")


if __name__ == "__main__":
    unittest.main(verbosity=2)
