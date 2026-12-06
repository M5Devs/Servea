#!/usr/bin/env python3
"""Integration tests for the Servea Hub marketplace and payment flow."""

import base64
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import unittest
import urllib.error
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from hub.app import create_server
from hub.auth import (
    AuthService,
    generate_totp_secret,
    provisioning_uri,
    totp,
    verify_totp,
)
from hub.db import HubDB
from hub.errors import ForbiddenError, InvalidSignature, ValidationError
from hub.market import (
    MarketService,
    do_broker_price_egp,
    do_tier_price_egp,
    validate_bench,
)
from hub.payments import (
    ClaimIssuer,
    KashierAdapter,
    MockPaymentAdapter,
    PaymentService,
    PaymobAdapter,
)

BENCH = os.path.join(ROOT, "toolkit", "bench", "servea-bench")
CLAIM = os.path.join(ROOT, "toolkit", "claim", "servea-claim")
BENCH_DATA = None
BENCH_TMP = None


def setUpModule():
    global BENCH_DATA, BENCH_TMP
    if not os.path.exists(BENCH):
        raise RuntimeError("servea-bench is not built; run `make` first")
    if not os.path.exists(CLAIM):
        raise RuntimeError("servea-claim is not built; run `make` first")
    BENCH_TMP = tempfile.mkdtemp(prefix="servea-hub-bench-")
    proc = subprocess.run(
        [BENCH, "--json", "--skip-net", "--cpu-seconds", "1", "--threads", "2",
         "--disk-mb", "4", "--mem-probe-mb", "8", "--disk-dir", BENCH_TMP],
        capture_output=True, text=True, timeout=120,
    )
    if proc.returncode != 0:
        raise RuntimeError(f"servea-bench failed: {proc.stderr or proc.stdout}")
    BENCH_DATA = json.loads(proc.stdout)


def tearDownModule():
    if BENCH_TMP:
        shutil.rmtree(BENCH_TMP, ignore_errors=True)


def make_stack(tmp):
    db = HubDB(os.path.join(tmp, "hub.db"))
    auth = AuthService(db)
    market = MarketService(db, auth)
    claim_state = os.path.join(tmp, "claims")
    payments = PaymentService(
        db, market, auth,
        claim_issuer=ClaimIssuer(binary=CLAIM, state_dir=claim_state),
    )
    return db, auth, market, payments


def new_user(auth, name):
    return auth.oauth_login("mock", name)


def verified_user(db, auth, name):
    user = new_user(auth, name)
    code = auth.request_phone_code(user["id"], "+201000000001")
    auth.verify_phone_code(user["id"], code)
    setup = auth.setup_totp(user["id"])
    auth.confirm_totp(user["id"], totp(setup["secret"]))
    db.backdate_user(user["id"], hours=25)
    return auth.get_user(user["id"])


def seed_node(market, host_id, tier="p2p", price=1200):
    return market.register_node(host_id, tier, BENCH_DATA, price, "host")


def accepted_deal(market, node_id, host_id, client_id, offer=1000, counter=1400):
    deal = market.create_offer(node_id, client_id, offer)
    deal = market.counter_offer(deal["id"], host_id, counter)
    return market.accept_deal(deal["id"], client_id)


def mock_body(session, deal_id, amount):
    return json.dumps(
        {
            "session_id": session["session_id"],
            "deal_id": deal_id,
            "amount_egp": amount,
            "status": "paid",
        },
        sort_keys=True,
        separators=(",", ":"),
    )


def mock_headers(payments, body):
    adapter = payments.adapters["mock"]
    return {"x-mock-signature": adapter.sign(body)}


def ed25519_key(seed=1):
    blob = (
        struct.pack(">I", 11)
        + b"ssh-ed25519"
        + struct.pack(">I", 32)
        + bytes([seed]) * 32
    )
    return "ssh-ed25519 " + base64.b64encode(blob).decode() + " hub@test"


class TotpTests(unittest.TestCase):
    def test_rfc6238_vector(self):
        secret = "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ"
        self.assertEqual(totp(secret, at_time=59, digits=8), "94287082")

    def test_generated_secret_roundtrip(self):
        secret = generate_totp_secret()
        now = 1_700_000_000
        code = totp(secret, at_time=now)
        self.assertTrue(verify_totp(secret, code, at_time=now))
        wrong = "000000" if code != "000000" else "111111"
        self.assertFalse(verify_totp(secret, wrong, at_time=now))

    def test_provisioning_uri(self):
        secret = generate_totp_secret()
        uri = provisioning_uri(secret, "Servea:42")
        self.assertTrue(uri.startswith("otpauth://totp/"))
        self.assertIn("secret=" + secret, uri)
        self.assertIn("issuer=Servea", uri)


class AuthFlowTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="servea-hub-auth-")
        self.db, self.auth, self.market, self.payments = make_stack(self.tmp)

    def tearDown(self):
        self.db.close()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_oauth_phone_totp_flow(self):
        user = new_user(self.auth, "alice")
        self.assertEqual(user["oauth_provider"], "mock")
        self.assertFalse(user["phone_verified"])
        self.assertFalse(user["totp_enabled"])
        self.assertFalse(user["eligible"])

        code = self.auth.request_phone_code(user["id"], "+20 100 000 0001")
        with self.assertRaises(ValidationError):
            self.auth.verify_phone_code(user["id"], "999999")
        user = self.auth.verify_phone_code(user["id"], code)
        self.assertTrue(user["phone_verified"])
        self.assertEqual(user["phone"], "+201000000001")

        setup = self.auth.setup_totp(user["id"])
        with self.assertRaises(ValidationError):
            self.auth.confirm_totp(user["id"], "000000")
        user = self.auth.confirm_totp(user["id"], totp(setup["secret"]))
        self.assertTrue(user["totp_enabled"])
        self.assertFalse(user["eligible"])
        self.assertEqual(user["eligibility_reason"], "probation")

        self.db.backdate_user(user["id"], hours=25)
        user = self.auth.get_user(user["id"])
        self.assertTrue(user["eligible"])
        self.assertIsNone(user["eligibility_reason"])

    def test_unknown_provider_and_bad_phone(self):
        with self.assertRaises(ValidationError):
            self.auth.oauth_login("unknown", "x")
        user = new_user(self.auth, "bob")
        with self.assertRaises(ValidationError):
            self.auth.request_phone_code(user["id"], "123")


class AntiBotGateTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="servea-hub-gate-")
        self.db, self.auth, self.market, self.payments = make_stack(self.tmp)
        self.host = verified_user(self.db, self.auth, "host")
        self.client = new_user(self.auth, "client")
        self.node = seed_node(self.market, self.host["id"])

    def tearDown(self):
        self.db.close()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_browse_and_offer_but_blocked_from_accepting(self):
        self.assertEqual(len(self.market.list_nodes()), 1)
        deal = self.market.create_offer(self.node["id"], self.client["id"], 1000)
        deal = self.market.counter_offer(deal["id"], self.host["id"], 1400)
        with self.assertRaises(ForbiddenError) as ctx:
            self.market.accept_deal(deal["id"], self.client["id"])
        self.assertEqual(ctx.exception.details["reason"], "phone_unverified")

        code = self.auth.request_phone_code(self.client["id"], "+201000000002")
        self.auth.verify_phone_code(self.client["id"], code)
        with self.assertRaises(ForbiddenError) as ctx:
            self.market.accept_deal(deal["id"], self.client["id"])
        self.assertEqual(ctx.exception.details["reason"], "totp_disabled")

        setup = self.auth.setup_totp(self.client["id"])
        self.auth.confirm_totp(self.client["id"], totp(setup["secret"]))
        with self.assertRaises(ForbiddenError) as ctx:
            self.market.accept_deal(deal["id"], self.client["id"])
        self.assertEqual(ctx.exception.details["reason"], "probation")

        self.db.backdate_user(self.client["id"], hours=25)
        deal = self.market.accept_deal(deal["id"], self.client["id"])
        self.assertEqual(deal["status"], "accepted")

    def test_checkout_blocked_for_unverified_client(self):
        deal = self.market.create_offer(self.node["id"], self.client["id"], 1000)
        deal = self.market.accept_deal(deal["id"], self.host["id"])
        with self.assertRaises(ForbiddenError):
            self.payments.create_checkout(
                deal["id"], self.client["id"], "mock", "vodafone_cash"
            )


class BenchValidationTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="servea-hub-bench-test-")
        self.db, self.auth, self.market, self.payments = make_stack(self.tmp)
        self.host = verified_user(self.db, self.auth, "host")

    def tearDown(self):
        self.db.close()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_real_bench_is_accepted(self):
        canonical = validate_bench(BENCH_DATA)
        parsed = json.loads(canonical)
        self.assertEqual(parsed["schema"], "servea.bench.v1")
        node = self.market.register_node(
            self.host["id"], "p2p", canonical, 1200, "host"
        )
        self.assertTrue(node["verified"])
        self.assertGreater(node["bench"]["cpu"]["score_mops"], 0)
        self.assertGreater(node["bench"]["ram"]["total_mb"], 0)
        self.assertGreater(node["bench"]["disk"]["write_mb_s"], 0)

    def test_invalid_bench_is_rejected(self):
        broken = dict(BENCH_DATA)
        broken["schema"] = "servea.bench.v0"
        cases = [
            {},
            broken,
            dict(BENCH_DATA, ok=False),
            dict(BENCH_DATA, disk=dict(BENCH_DATA["disk"], verified=False)),
            dict(BENCH_DATA, cpu=dict(BENCH_DATA["cpu"], score_mops=0)),
        ]
        for case in cases:
            with self.assertRaises(ValidationError):
                validate_bench(case)
            with self.assertRaises(ValidationError):
                self.market.register_node(
                    self.host["id"], "p2p", case, 1200, "host"
                )


class PricingTests(unittest.TestCase):
    def test_broker_formula(self):
        self.assertEqual(do_broker_price_egp(6, 50, 10, 50), 360.0)
        self.assertEqual(do_broker_price_egp(5.5, 50.25, 7.5, 20), 303.88)

    def test_tier_price(self):
        self.assertEqual(do_tier_price_egp("s-1vcpu-1gb", 50), 300.0)
        with self.assertRaises(ValidationError):
            do_tier_price_egp("does-not-exist", 50)


class HagglingPaymentTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="servea-hub-pay-")
        self.db, self.auth, self.market, self.payments = make_stack(self.tmp)
        self.host = verified_user(self.db, self.auth, "host")
        self.client = verified_user(self.db, self.auth, "client")
        self.node = seed_node(self.market, self.host["id"])

    def tearDown(self):
        self.db.close()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_full_haggling_and_claim_lifecycle(self):
        deal = accepted_deal(
            self.market, self.node["id"], self.host["id"], self.client["id"]
        )
        self.assertEqual(deal["status"], "accepted")
        checkout = self.payments.create_checkout(
            deal["id"], self.client["id"], "mock", "vodafone_cash"
        )
        body = mock_body(checkout, deal["id"], 1400)
        with self.assertRaises(InvalidSignature):
            self.payments.handle_webhook(
                "mock", {"x-mock-signature": "bad"}, body
            )
        self.assertEqual(self.market.get_deal(deal["id"])["status"], "accepted")

        result = self.payments.handle_webhook(
            "mock", mock_headers(self.payments, body), body
        )
        self.assertEqual(result["deal"]["status"], "paid")
        self.assertEqual(result["deal"]["escrow_amount_egp"], 1400)
        self.assertTrue(result["deal"]["claim_token_issued"])
        token = result["claim"]["token"]
        self.assertRegex(token, r"^[A-Za-z0-9_-]{43}$")
        state_file = result["claim"]["state_file"]
        self.assertTrue(os.path.isfile(state_file))
        self.assertEqual(os.stat(state_file).st_mode & 0o777, 0o600)
        with open(state_file, encoding="utf-8") as handle:
            content = handle.read()
        self.assertNotIn(token, content)
        self.assertIn("sandbox_id=servea-node-", content)

        again = self.payments.handle_webhook(
            "mock", mock_headers(self.payments, body), body
        )
        self.assertEqual(again["claim"]["token"], token)
        self.assertEqual(len(os.listdir(os.path.dirname(state_file))), 1)

        claim = self.payments.get_claim(deal["id"], self.client["id"])
        self.assertEqual(claim["token"], token)
        with self.assertRaises(ValidationError):
            self.payments.get_claim(deal["id"], self.host["id"])

        auth_keys = os.path.join(self.tmp, "home", ".ssh", "authorized_keys")
        first = subprocess.run(
            [CLAIM, "redeem", "--token", token, "--owner", "client",
             "--auth-keys", auth_keys,
             "--state-dir", self.payments.claim_issuer.state_dir,
             "--ssh-key", ed25519_key(), "--json"],
            capture_output=True, text=True, timeout=30,
        )
        self.assertEqual(first.returncode, 0, first.stderr or first.stdout)
        second = subprocess.run(
            [CLAIM, "redeem", "--token", token, "--owner", "client",
             "--auth-keys", auth_keys,
             "--state-dir", self.payments.claim_issuer.state_dir,
             "--ssh-key", ed25519_key(2), "--json"],
            capture_output=True, text=True, timeout=30,
        )
        self.assertEqual(second.returncode, 2, second.stderr or second.stdout)

    def test_kashier_signature(self):
        adapter = KashierAdapter(merchant_id="MID", api_key="kashier-secret")
        deal = {"id": 7}
        session = adapter.create_checkout(deal, 250, "fawry")
        payload = {
            "session_id": session.session_id,
            "deal_id": 7,
            "amount_egp": 250,
            "status": "paid",
            "signatureKeys": ["amount_egp", "session_id", "status"],
        }
        body = json.dumps(payload, sort_keys=True)
        signature = adapter.sign_payload(payload)
        event = adapter.verify_webhook(
            {"x-kashier-signature": signature}, body
        )
        self.assertEqual(event.session_id, session.session_id)
        self.assertEqual(event.amount_egp, 250)
        with self.assertRaises(InvalidSignature):
            adapter.verify_webhook({"x-kashier-signature": "bad"}, body)

    def test_paymob_signature(self):
        adapter = PaymobAdapter(hmac_secret="paymob-secret")
        obj = {
            "amount_cents": 25000,
            "created_at": "2026-12-06T00:00:00Z",
            "currency": "EGP",
            "error_occured": False,
            "has_parent_transaction": False,
            "id": 1,
            "integration_id": 2,
            "is_3d_secure": True,
            "is_auth": False,
            "is_capture": False,
            "is_refunded": False,
            "is_standalone_payment": True,
            "is_voided": False,
            "order": {"id": 3, "merchant_order_id": "paymob_7_abc"},
            "owner": 4,
            "pending": False,
            "source_data": {"pan": "2346", "sub_type": "MasterCard", "type": "card"},
            "success": True,
        }
        signature = adapter.sign_payload(obj)
        body = json.dumps({"obj": obj, "hmac": signature})
        event = adapter.verify_webhook({}, body)
        self.assertEqual(event.session_id, "paymob_7_abc")
        self.assertEqual(event.amount_egp, 250)
        self.assertEqual(event.status, "paid")
        with self.assertRaises(InvalidSignature):
            adapter.verify_webhook({}, json.dumps({"obj": obj, "hmac": "bad"}))


class HttpApiTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="servea-hub-http-")
        self.server = create_server(
            "127.0.0.1", 0,
            db_path=os.path.join(self.tmp, "hub.db"),
            claim_bin=CLAIM,
            claim_state_dir=os.path.join(self.tmp, "claims"),
            dev_mode=True,
        )
        self.thread = threading.Thread(
            target=self.server.serve_forever, daemon=True
        )
        self.thread.start()
        self.base = f"http://127.0.0.1:{self.server.server_port}"

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.server.app.close()
        shutil.rmtree(self.tmp, ignore_errors=True)

    def request(self, method, path, payload=None, raw=None, headers=None):
        data = raw
        request_headers = dict(headers or {})
        if payload is not None:
            data = json.dumps(payload).encode("utf-8")
            request_headers.setdefault("Content-Type", "application/json")
        request = urllib.request.Request(
            self.base + path, data=data, method=method,
            headers=request_headers,
        )
        try:
            with urllib.request.urlopen(request, timeout=15) as response:
                return response.status, json.loads(response.read() or b"{}")
        except urllib.error.HTTPError as exc:
            return exc.code, json.loads(exc.read() or b"{}")

    def make_http_user(self, name, verified=True):
        status, data = self.request(
            "POST", "/api/auth/oauth",
            {"provider": "mock", "code": name},
        )
        self.assertEqual(status, 200, data)
        user = data["user"]
        if not verified:
            return user
        status, data = self.request(
            "POST", "/api/auth/phone/request",
            {"user_id": user["id"], "phone": "+201000000001"},
        )
        self.assertEqual(status, 200, data)
        status, data = self.request(
            "POST", "/api/auth/phone/verify",
            {"user_id": user["id"], "code": data["code"]},
        )
        self.assertEqual(status, 200, data)
        status, data = self.request(
            "POST", "/api/auth/totp/setup", {"user_id": user["id"]}
        )
        self.assertEqual(status, 200, data)
        status, data = self.request(
            "POST", "/api/auth/totp/confirm",
            {"user_id": user["id"], "code": totp(data["secret"])},
        )
        self.assertEqual(status, 200, data)
        self.server.app.db.backdate_user(user["id"], hours=25)
        return self.server.app.auth.get_user(user["id"])

    def test_health_and_static_ui(self):
        status, data = self.request("GET", "/api/health")
        self.assertEqual(status, 200)
        self.assertTrue(data["ok"])
        self.assertEqual(data["service"], "servea-hub")
        self.assertTrue(data["dev_mode"])
        with urllib.request.urlopen(self.base + "/", timeout=15) as response:
            html = response.read().decode("utf-8")
        self.assertIn("Servea Hub", html)
        self.assertIn("/static/app.js", html)
        with urllib.request.urlopen(self.base + "/static/app.js", timeout=15) as response:
            script = response.read().decode("utf-8")
        self.assertIn("loadNodes", script)

    def test_full_http_lifecycle(self):
        host = self.make_http_user("http-host")
        client = self.make_http_user("http-client")
        status, data = self.request(
            "POST", "/api/nodes",
            {
                "host_user_id": host["id"],
                "tier": "p2p",
                "bench": BENCH_DATA,
                "asking_price_egp": 1200,
                "relay_subdomain": "http-host",
            },
        )
        self.assertEqual(status, 201, data)
        node_id = data["node"]["id"]
        status, data = self.request("GET", "/api/nodes")
        self.assertEqual(status, 200)
        self.assertTrue(any(node["id"] == node_id for node in data["nodes"]))

        status, data = self.request(
            "POST", f"/api/nodes/{node_id}/offers",
            {"client_user_id": client["id"], "offered_price_egp": 1000},
        )
        self.assertEqual(status, 201, data)
        deal_id = data["deal"]["id"]
        status, data = self.request(
            "POST", f"/api/deals/{deal_id}/counter",
            {"host_user_id": host["id"], "price_egp": 1400},
        )
        self.assertEqual(status, 200, data)
        self.assertEqual(data["deal"]["status"], "countered")
        status, data = self.request(
            "POST", f"/api/deals/{deal_id}/accept",
            {"user_id": client["id"]},
        )
        self.assertEqual(status, 200, data)
        self.assertEqual(data["deal"]["status"], "accepted")

        status, data = self.request(
            "POST", f"/api/deals/{deal_id}/checkout",
            {"client_user_id": client["id"], "provider": "mock",
             "method": "vodafone_cash"},
        )
        self.assertEqual(status, 201, data)
        session = data["checkout"]
        body = mock_body(session, deal_id, 1400)
        signature = self.server.app.payments.adapters["mock"].sign(body)
        status, data = self.request(
            "POST", "/api/payments/webhook/mock",
            raw=body.encode("utf-8"),
            headers={
                "Content-Type": "application/json",
                "X-Mock-Signature": signature,
            },
        )
        self.assertEqual(status, 200, data)
        self.assertEqual(data["deal"]["status"], "paid")
        self.assertEqual(data["deal"]["escrow_amount_egp"], 1400)
        self.assertTrue(data["deal"]["claim_token_issued"])

        status, data = self.request(
            "GET", f"/api/deals/{deal_id}/claim?user_id={client['id']}"
        )
        self.assertEqual(status, 200, data)
        self.assertRegex(data["claim"]["token"], r"^[A-Za-z0-9_-]{43}$")

        status, data = self.request(
            "POST", f"/api/deals/{deal_id}/activate",
            {"host_user_id": host["id"]},
        )
        self.assertEqual(status, 200, data)
        self.assertEqual(data["deal"]["status"], "active")

    def test_http_anti_bot_403(self):
        host = self.make_http_user("unverified-host", verified=False)
        client = self.make_http_user("verified-client")
        status, data = self.request(
            "POST", "/api/nodes",
            {
                "host_user_id": host["id"],
                "tier": "p2p",
                "bench": BENCH_DATA,
                "asking_price_egp": 900,
            },
        )
        self.assertEqual(status, 201, data)
        node_id = data["node"]["id"]
        status, data = self.request(
            "POST", f"/api/nodes/{node_id}/offers",
            {"client_user_id": client["id"], "offered_price_egp": 800},
        )
        self.assertEqual(status, 201, data)
        deal_id = data["deal"]["id"]
        status, data = self.request(
            "POST", f"/api/deals/{deal_id}/accept",
            {"user_id": host["id"]},
        )
        self.assertEqual(status, 403, data)
        self.assertEqual(data["error"]["code"], "account_not_eligible")
        self.assertEqual(data["error"]["details"]["reason"], "phone_unverified")


if __name__ == "__main__":
    unittest.main(verbosity=2)
