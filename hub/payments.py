"""Payment adapters for Egyptian gateways and one-time claim issuance."""

from __future__ import annotations

import hashlib
import hmac
import json
import os
import secrets
import subprocess
import urllib.parse
from dataclasses import dataclass
from abc import ABC, abstractmethod

from .errors import (
    ClaimError,
    ConflictError,
    InvalidSignature,
    NotFoundError,
    PaymentError,
    ValidationError,
)

EGYPTIAN_METHODS = (
    "vodafone_cash",
    "orange_cash",
    "etisalat_cash",
    "we_pay",
    "instapay",
    "fawry",
)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_CLAIM_BIN = os.path.join(ROOT, "toolkit", "claim", "servea-claim")
DEFAULT_CLAIM_STATE_DIR = os.path.join(ROOT, "hub", ".claim-state")


@dataclass
class CheckoutSession:
    provider: str
    session_id: str
    checkout_url: str
    amount_egp: int
    method: str
    deal_id: int
    raw: dict

    def to_dict(self):
        return {
            "provider": self.provider,
            "session_id": self.session_id,
            "checkout_url": self.checkout_url,
            "amount_egp": self.amount_egp,
            "method": self.method,
            "deal_id": self.deal_id,
            "raw": self.raw,
        }


@dataclass
class WebhookEvent:
    provider: str
    session_id: str
    deal_id: int
    amount_egp: int
    status: str
    signature_valid: bool
    raw: dict


class PaymentAdapter(ABC):
    name = "payment"
    methods = EGYPTIAN_METHODS

    def supports(self, method):
        return method in self.methods

    @abstractmethod
    def create_checkout(self, deal, amount_egp, method, return_url=None):
        raise NotImplementedError

    @abstractmethod
    def verify_webhook(self, headers, body):
        raise NotImplementedError


def _headers_lower(headers):
    return {str(key).lower(): value for key, value in (headers or {}).items()}


def _body_bytes(body):
    if isinstance(body, bytes):
        return body
    if isinstance(body, str):
        return body.encode("utf-8")
    return json.dumps(body, sort_keys=True, separators=(",", ":")).encode("utf-8")


def _json_body(body):
    try:
        data = json.loads(_body_bytes(body).decode("utf-8"))
    except (ValueError, UnicodeDecodeError) as exc:
        raise ValidationError("webhook body must be valid JSON") from exc
    if not isinstance(data, dict):
        raise ValidationError("webhook body must be a JSON object")
    return data


def _session_id(prefix, deal_id):
    return f"{prefix}_{deal_id}_{secrets.token_hex(8)}"


def _paid_status(status):
    return str(status or "").lower() in {
        "paid", "success", "succeeded", "captured", "completed",
    }


class MockPaymentAdapter(PaymentAdapter):
    name = "mock"

    def __init__(self, secret="mock-secret"):
        self.secret = secret

    def create_checkout(self, deal, amount_egp, method, return_url=None):
        session_id = _session_id("mock", deal["id"])
        return CheckoutSession(
            provider=self.name,
            session_id=session_id,
            checkout_url=f"mock://checkout/{session_id}",
            amount_egp=int(amount_egp),
            method=method,
            deal_id=deal["id"],
            raw={"return_url": return_url},
        )

    def sign(self, body):
        return hmac.new(
            str(self.secret).encode("utf-8"), _body_bytes(body), hashlib.sha256
        ).hexdigest()

    def verify_webhook(self, headers, body):
        signature = _headers_lower(headers).get("x-mock-signature", "")
        expected = self.sign(body)
        if not signature or not hmac.compare_digest(expected, signature):
            raise InvalidSignature("invalid mock payment signature")
        data = _json_body(body)
        if not data.get("session_id"):
            raise ValidationError("webhook is missing session_id")
        amount = int(data.get("amount_egp", 0))
        return WebhookEvent(
            provider=self.name,
            session_id=str(data["session_id"]),
            deal_id=int(data.get("deal_id", 0)),
            amount_egp=amount,
            status=str(data.get("status", "paid")),
            signature_valid=True,
            raw=data,
        )


class KashierAdapter(PaymentAdapter):
    name = "kashier"

    def __init__(self, merchant_id=None, api_key=None,
                 base_url="https://checkout.kashier.io"):
        self.merchant_id = merchant_id or os.environ.get("KASHIER_MERCHANT_ID", "test")
        self.api_key = api_key or os.environ.get("KASHIER_API_KEY", "test")
        self.base_url = base_url

    def _signature_message(self, data):
        keys = data.get("signatureKeys")
        if not isinstance(keys, list) or not keys:
            keys = ["session_id", "amount_egp", "status"]
        # Kashier's payment webhook signs the listed keys in sorted order.
        keys = sorted(keys)
        parts = []
        for key in keys:
            value = data.get(key, "")
            parts.append(
                f"{key}={urllib.parse.quote(str(value), safe='')}"
            )
        return "&".join(parts)

    def sign_payload(self, data):
        return hmac.new(
            self.api_key.encode("utf-8"),
            self._signature_message(data).encode("utf-8"),
            hashlib.sha256,
        ).hexdigest()

    def create_checkout(self, deal, amount_egp, method, return_url=None):
        session_id = _session_id("kashier", deal["id"])
        query = {
            "merchantId": self.merchant_id,
            "orderId": session_id,
            "amount": str(int(amount_egp)),
            "currency": "EGP",
            "paymentMethod": method,
        }
        if return_url:
            query["redirectUrl"] = return_url
        url = self.base_url + "?" + urllib.parse.urlencode(query)
        return CheckoutSession(
            provider=self.name,
            session_id=session_id,
            checkout_url=url,
            amount_egp=int(amount_egp),
            method=method,
            deal_id=deal["id"],
            raw={"merchant_id": self.merchant_id},
        )

    def verify_webhook(self, headers, body):
        data = _json_body(body)
        signature = _headers_lower(headers).get("x-kashier-signature", "")
        expected = self.sign_payload(data)
        if not signature or not hmac.compare_digest(expected, signature):
            raise InvalidSignature("invalid Kashier webhook signature")
        session_id = (
            data.get("session_id")
            or data.get("orderId")
            or data.get("merchantOrderId")
        )
        if not session_id:
            raise ValidationError("Kashier webhook is missing an order id")
        amount = data.get("amount_egp", data.get("amount", 0))
        try:
            amount = int(float(amount))
        except (TypeError, ValueError) as exc:
            raise ValidationError("invalid Kashier amount") from exc
        return WebhookEvent(
            provider=self.name,
            session_id=str(session_id),
            deal_id=int(data.get("deal_id", 0)),
            amount_egp=amount,
            status=str(data.get("status", data.get("paymentStatus", "paid"))),
            signature_valid=True,
            raw=data,
        )


class PaymobAdapter(PaymentAdapter):
    name = "paymob"

    # Paymob's HMAC is a concatenation of these fields in this exact order.
    SIGNED_FIELDS = (
        "amount_cents", "created_at", "currency", "error_occured",
        "has_parent_transaction", "id", "integration_id", "is_3d_secure",
        "is_auth", "is_capture", "is_refunded", "is_standalone_payment",
        "is_voided", "order.id", "order.merchant_order_id", "owner",
        "pending", "source_data.pan", "source_data.sub_type",
        "source_data.type", "success",
    )

    def __init__(self, hmac_secret=None, public_key=None, integration_id=None):
        self.hmac_secret = hmac_secret or os.environ.get(
            "PAYMOB_HMAC_SECRET", "test"
        )
        self.public_key = public_key or os.environ.get("PAYMOB_PUBLIC_KEY", "")
        self.integration_id = integration_id or os.environ.get(
            "PAYMOB_INTEGRATION_ID", ""
        )

    @staticmethod
    def _get_path(data, path):
        current = data
        for part in path.split("."):
            if not isinstance(current, dict) or part not in current:
                return ""
            current = current[part]
        return current

    @classmethod
    def _canonical_value(cls, value):
        if isinstance(value, bool):
            return "true" if value else "false"
        if value is None:
            return ""
        return str(value)

    @classmethod
    def signature_message(cls, data):
        return "".join(
            cls._canonical_value(cls._get_path(data, field))
            for field in cls.SIGNED_FIELDS
        )

    def sign_payload(self, data):
        return hmac.new(
            self.hmac_secret.encode("utf-8"),
            self.signature_message(data).encode("utf-8"),
            hashlib.sha256,
        ).hexdigest()

    def create_checkout(self, deal, amount_egp, method, return_url=None):
        session_id = _session_id("paymob", deal["id"])
        query = {"merchant_order_id": session_id}
        if self.public_key:
            query["publicKey"] = self.public_key
        if return_url:
            query["redirect_url"] = return_url
        url = "https://accept.paymob.com/unifiedcheckout/?" + urllib.parse.urlencode(query)
        return CheckoutSession(
            provider=self.name,
            session_id=session_id,
            checkout_url=url,
            amount_egp=int(amount_egp),
            method=method,
            deal_id=deal["id"],
            raw={"integration_id": self.integration_id},
        )

    def verify_webhook(self, headers, body):
        data = _json_body(body)
        obj = data.get("obj", data)
        signature = (
            _headers_lower(headers).get("x-paymob-signature")
            or data.get("hmac")
            or obj.get("hmac")
            or ""
        )
        expected = self.sign_payload(obj)
        if not signature or not hmac.compare_digest(expected, signature):
            raise InvalidSignature("invalid Paymob webhook signature")
        session_id = (
            self._get_path(obj, "order.merchant_order_id")
            or obj.get("merchant_order_id")
            or obj.get("session_id")
        )
        if not session_id:
            raise ValidationError("Paymob webhook is missing merchant_order_id")
        amount_cents = self._get_path(obj, "amount_cents") or self._get_path(
            obj, "order.amount_cents"
        )
        try:
            amount_egp = int(round(int(amount_cents) / 100))
        except (TypeError, ValueError) as exc:
            raise ValidationError("invalid Paymob amount") from exc
        success_value = obj.get("success")
        if isinstance(success_value, str):
            success = success_value.strip().lower() in ("true", "1", "yes")
        else:
            success = bool(success_value)
        return WebhookEvent(
            provider=self.name,
            session_id=str(session_id),
            deal_id=int(obj.get("deal_id", 0) or 0),
            amount_egp=amount_egp,
            status="paid" if success else "failed",
            signature_valid=True,
            raw=data,
        )


def default_adapters():
    return {
        "mock": MockPaymentAdapter(os.environ.get("MOCK_PAYMENT_SECRET", "mock-secret")),
        "kashier": KashierAdapter(),
        "paymob": PaymobAdapter(),
    }


class ClaimIssuer:
    """Invoke the compiled C11 ``servea-claim issue`` command."""

    def __init__(self, binary=None, state_dir=None, ttl_sec=None):
        self.binary = (
            binary
            or os.environ.get("SERVEA_CLAIM_BIN")
            or os.environ.get("HUB_CLAIM_BIN")
            or DEFAULT_CLAIM_BIN
        )
        self.state_dir = (
            state_dir
            or os.environ.get("SERVEA_CLAIM_STATE_DIR")
            or os.environ.get("HUB_CLAIM_STATE_DIR")
            or DEFAULT_CLAIM_STATE_DIR
        )
        ttl = (
            ttl_sec if ttl_sec is not None
            else os.environ.get("SERVEA_CLAIM_TTL_SEC")
            or os.environ.get("HUB_CLAIM_TTL_SEC", "900")
        )
        self.ttl_sec = int(ttl)

    def issue(self, deal, node):
        if not os.path.isfile(self.binary) or not os.access(self.binary, os.X_OK):
            raise ClaimError(f"servea-claim binary is not executable: {self.binary}")
        os.makedirs(self.state_dir, mode=0o700, exist_ok=True)
        sandbox_id = f"servea-node-{node['id']}-deal-{deal['id']}"
        command = [
            self.binary, "issue",
            "--sandbox-id", sandbox_id,
            "--ttl-sec", str(self.ttl_sec),
            "--state-dir", self.state_dir,
            "--json",
        ]
        try:
            proc = subprocess.run(
                command, capture_output=True, text=True, timeout=30
            )
        except (OSError, subprocess.TimeoutExpired) as exc:
            raise ClaimError(f"could not run servea-claim: {exc}") from exc
        if proc.returncode != 0:
            detail = (proc.stderr or proc.stdout).strip()
            raise ClaimError(f"servea-claim failed: {detail}")
        try:
            data = json.loads(proc.stdout)
        except ValueError as exc:
            raise ClaimError("servea-claim returned invalid JSON") from exc
        if not data.get("token") or not data.get("state_file"):
            raise ClaimError("servea-claim did not return a token and state file")
        return data


class PaymentService:
    def __init__(self, db, market, auth, claim_issuer=None, adapters=None):
        self.db = db
        self.market = market
        self.auth = auth
        self.claim_issuer = claim_issuer or ClaimIssuer()
        self.adapters = adapters or default_adapters()

    def _adapter(self, provider):
        adapter = self.adapters.get(str(provider or "").lower())
        if adapter is None:
            raise ValidationError(f"unsupported payment provider: {provider}")
        return adapter

    def create_checkout(self, deal_id, user_id, provider, method,
                        return_url=None):
        deal = self.db.get_deal(deal_id)
        if deal is None:
            raise NotFoundError("deal not found")
        if int(user_id) != int(deal["client_user_id"]):
            raise ValidationError("only the client can pay for a deal")
        if deal["status"] != "accepted":
            raise ConflictError("deal must be accepted before checkout")
        self.auth.require_eligible(user_id)
        adapter = self._adapter(provider)
        if not adapter.supports(method):
            raise ValidationError(f"{provider} does not support {method}")
        amount = int(deal["offered_price_egp"])
        session = adapter.create_checkout(deal, amount, method, return_url)
        payment = self.db.create_payment(
            deal_id, adapter.name, method, session.session_id, amount
        )
        payload = session.to_dict()
        payload["payment_id"] = payment["id"]
        return payload

    def _issue_claim(self, deal):
        node = self.db.get_node(deal["node_id"])
        if node is None:
            raise ClaimError("node disappeared before claim issuance")
        claim = self.claim_issuer.issue(deal, node)
        deal = self.db.update_deal(
            deal["id"],
            claim_token=claim["token"],
            claim_state_file=claim["state_file"],
            claim_expires_at=int(claim.get("expires_at", 0)),
            claim_token_issued=1,
        )
        self.db.set_node_status(node["id"], "rented")
        return deal, claim

    def _claim_payload(self, deal):
        return {
            "token": deal["claim_token"],
            "state_file": deal["claim_state_file"],
            "expires_at": deal["claim_expires_at"],
        }

    def handle_webhook(self, provider, headers, body):
        adapter = self._adapter(provider)
        event = adapter.verify_webhook(headers, body)
        payment = self.db.get_payment_by_session(event.session_id)
        if payment is None:
            raise NotFoundError("payment session not found")
        if int(event.amount_egp) != int(payment["amount_egp"]):
            raise ValidationError("webhook amount does not match the checkout")
        if not _paid_status(event.status):
            raise PaymentError(f"payment was not successful: {event.status}")

        deal = self.db.get_deal(payment["deal_id"])
        if deal is None:
            raise NotFoundError("deal not found")
        if deal["status"] not in ("accepted", "paid", "active"):
            raise ConflictError("deal is not awaiting payment")
        if payment["status"] != "paid":
            payment = self.db.mark_payment_paid(payment["session_id"])
        if deal["status"] == "accepted":
            deal = self.db.update_deal(
                deal["id"],
                status="paid",
                escrow_amount_egp=int(payment["amount_egp"]),
            )
        elif deal["status"] == "paid" and int(deal["escrow_amount_egp"]) != int(payment["amount_egp"]):
            deal = self.db.update_deal(
                deal["id"], escrow_amount_egp=int(payment["amount_egp"])
            )
        if not deal["claim_token_issued"]:
            deal, claim = self._issue_claim(deal)
        else:
            claim = self._claim_payload(deal)
        return {
            "payment": dict(payment),
            "deal": self.market.deal_view(deal, include_claim=True),
            "claim": claim,
        }

    def get_claim(self, deal_id, user_id):
        deal = self.db.get_deal(deal_id)
        if deal is None:
            raise NotFoundError("deal not found")
        if int(user_id) != int(deal["client_user_id"]):
            raise ValidationError("only the client can claim this server")
        self.auth.require_eligible(user_id)
        if not deal["claim_token_issued"]:
            raise ConflictError("the claim token has not been issued yet")
        return self._claim_payload(deal)

    def dev_pay(self, session_id):
        """Sign and deliver a mock webhook for the local dashboard."""
        payment = self.db.get_payment_by_session(session_id)
        if payment is None:
            raise NotFoundError("payment session not found")
        adapter = self.adapters.get("mock")
        if adapter is None:
            raise PaymentError("mock adapter is not configured")
        payload = {
            "session_id": payment["session_id"],
            "deal_id": payment["deal_id"],
            "amount_egp": payment["amount_egp"],
            "status": "paid",
        }
        body = json.dumps(payload, sort_keys=True, separators=(",", ":"))
        headers = {"x-mock-signature": adapter.sign(body)}
        return self.handle_webhook("mock", headers, body)
