"""Marketplace, haggling and DigitalOcean broker pricing."""

from __future__ import annotations

import json
import re
from decimal import Decimal, ROUND_HALF_UP

from .errors import ConflictError, NotFoundError, ValidationError

BENCH_SCHEMA = "servea.bench.v1"
NODE_TIERS = ("p2p", "do_broker")
RELAY_RE = re.compile(r"^[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?$")

# Monthly DigitalOcean droplet prices in USD.  The relay/hub can add FX, gateway
# fees and a margin on top; this table is intentionally small and explicit.
DO_TIERS = {
    "s-1vcpu-1gb": Decimal("6.00"),
    "s-1vcpu-2gb": Decimal("12.00"),
    "s-2vcpu-2gb": Decimal("18.00"),
    "s-2vcpu-4gb": Decimal("24.00"),
    "s-4vcpu-8gb": Decimal("48.00"),
    "s-8vcpu-16gb": Decimal("96.00"),
}


def _number(value, field):
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        raise ValidationError(f"bench field {field} must be a number")
    return float(value)


def _positive(value, field):
    number = _number(value, field)
    if number <= 0:
        raise ValidationError(f"bench field {field} must be positive")
    return number


def validate_bench(document):
    """Validate a ``servea.bench.v1`` document and return canonical JSON.

    Only completed CPU, RAM and disk measurements are accepted.  A skipped
    network probe is fine because nodes may be registered offline.
    """
    if isinstance(document, str):
        try:
            document = json.loads(document)
        except ValueError as exc:
            raise ValidationError("bench JSON is not valid JSON") from exc
    if not isinstance(document, dict):
        raise ValidationError("bench payload must be a JSON object")
    if document.get("schema") != BENCH_SCHEMA:
        raise ValidationError(f"bench schema must be {BENCH_SCHEMA}")
    if document.get("ok") is not True:
        raise ValidationError("bench result is not OK")

    cpu = document.get("cpu")
    ram = document.get("ram")
    disk = document.get("disk")
    if not isinstance(cpu, dict) or not isinstance(ram, dict) or not isinstance(disk, dict):
        raise ValidationError("bench must include cpu, ram and disk objects")
    if cpu.get("ran") is not True or cpu.get("ok") is not True:
        raise ValidationError("CPU benchmark did not complete")
    if ram.get("ran") is not True or ram.get("ok") is not True:
        raise ValidationError("RAM benchmark did not complete")
    if disk.get("ran") is not True or disk.get("ok") is not True:
        raise ValidationError("disk benchmark did not complete")
    if disk.get("verified") is not True:
        raise ValidationError("disk benchmark was not verified")

    try:
        cores = int(cpu.get("logical_cores", 0))
    except (TypeError, ValueError) as exc:
        raise ValidationError("bench logical_cores must be an integer") from exc
    if cores < 1:
        raise ValidationError("bench must report at least one CPU core")
    _positive(cpu.get("score_mops"), "cpu.score_mops")
    _positive(ram.get("total_mb"), "ram.total_mb")
    _positive(disk.get("write_mb_s"), "disk.write_mb_s")
    _positive(disk.get("read_mb_s"), "disk.read_mb_s")

    return json.dumps(document, sort_keys=True, separators=(",", ":"))


def bench_summary(document):
    if isinstance(document, str):
        document = json.loads(document)
    cpu = document.get("cpu") or {}
    ram = document.get("ram") or {}
    disk = document.get("disk") or {}
    network = document.get("network") or {}
    return {
        "cpu": {
            "model": cpu.get("model", ""),
            "logical_cores": cpu.get("logical_cores", 0),
            "physical_cores": cpu.get("physical_cores", 0),
            "score_mops": cpu.get("score_mops", 0),
        },
        "ram": {
            "total_mb": ram.get("total_mb", 0),
            "available_mb": ram.get("available_mb", 0),
        },
        "disk": {
            "write_mb_s": disk.get("write_mb_s", 0),
            "read_mb_s": disk.get("read_mb_s", 0),
        },
        "network": {
            "skipped": bool(network.get("skipped", True)),
            "latency_ms": network.get("latency_ms", 0),
            "download_mbps": network.get("download_mbps", 0),
        },
    }


def do_broker_price_egp(usd_price, fx_rate, gateway_fee_egp=0, margin_egp=0):
    """Return ``usd * fx + gateway_fee + margin`` rounded to piastres."""
    try:
        usd = Decimal(str(usd_price))
        fx = Decimal(str(fx_rate))
        fee = Decimal(str(gateway_fee_egp))
        margin = Decimal(str(margin_egp))
    except Exception as exc:
        raise ValidationError("invalid DigitalOcean pricing inputs") from exc
    if usd < 0 or fx <= 0 or fee < 0 or margin < 0:
        raise ValidationError("DigitalOcean pricing inputs must be non-negative")
    total = (usd * fx) + fee + margin
    return float(total.quantize(Decimal("0.01"), rounding=ROUND_HALF_UP))


def do_tier_price_egp(size, fx_rate, gateway_fee_egp=0, margin_egp=0):
    if size not in DO_TIERS:
        raise ValidationError(f"unknown DigitalOcean size: {size}")
    return do_broker_price_egp(
        DO_TIERS[size], fx_rate, gateway_fee_egp, margin_egp
    )


class MarketService:
    def __init__(self, db, auth):
        self.db = db
        self.auth = auth

    def _require_node(self, node_id):
        node = self.db.get_node(node_id)
        if node is None:
            raise NotFoundError("node not found")
        return node

    def _require_deal(self, deal_id):
        deal = self.db.get_deal(deal_id)
        if deal is None:
            raise NotFoundError("deal not found")
        return deal

    def _require_user(self, user_id):
        user = self.db.get_user(user_id)
        if user is None:
            raise NotFoundError("user not found")
        return user

    def node_view(self, node):
        return {
            "id": node["id"],
            "host_user_id": node["host_user_id"],
            "tier": node["tier"],
            "tier_label": "P2P" if node["tier"] == "p2p" else "DigitalOcean Pro",
            "asking_price_egp": node["asking_price_egp"],
            "relay_subdomain": node["relay_subdomain"],
            "status": node["status"],
            "created_at": node["created_at"],
            "bench": bench_summary(node["bench_json"]),
            "verified": True,
        }

    def register_node(self, host_user_id, tier, bench, asking_price_egp,
                      relay_subdomain=None):
        self._require_user(host_user_id)
        if tier not in NODE_TIERS:
            raise ValidationError(f"tier must be one of {', '.join(NODE_TIERS)}")
        try:
            price = int(asking_price_egp)
        except (TypeError, ValueError) as exc:
            raise ValidationError("asking_price_egp must be an integer") from exc
        if price <= 0:
            raise ValidationError("asking_price_egp must be positive")
        if relay_subdomain:
            relay_subdomain = str(relay_subdomain).strip().lower()
            if not RELAY_RE.match(relay_subdomain):
                raise ValidationError("relay_subdomain is not a valid DNS label")
        bench_json = validate_bench(bench)
        node = self.db.create_node(
            host_user_id, tier, bench_json, price, relay_subdomain
        )
        return self.node_view(node)

    def list_nodes(self, status="online"):
        if status == "all":
            rows = self.db.list_nodes()
        else:
            rows = self.db.list_nodes(status=status)
        return [self.node_view(row) for row in rows]

    def get_node(self, node_id):
        return self.node_view(self._require_node(node_id))

    def deal_view(self, deal, include_claim=False):
        node = self._require_node(deal["node_id"])
        view = {
            "id": deal["id"],
            "node_id": deal["node_id"],
            "client_user_id": deal["client_user_id"],
            "offered_price_egp": deal["offered_price_egp"],
            "status": deal["status"],
            "escrow_amount_egp": deal["escrow_amount_egp"],
            "claim_token_issued": bool(deal["claim_token_issued"]),
            "claim_expires_at": deal["claim_expires_at"],
            "created_at": deal["created_at"],
            "updated_at": deal["updated_at"],
            "node": self.node_view(node),
        }
        if include_claim and deal["claim_token_issued"]:
            view["claim_token"] = deal["claim_token"]
            view["claim_state_file"] = deal["claim_state_file"]
        return view

    def get_deal(self, deal_id, include_claim=False):
        return self.deal_view(self._require_deal(deal_id), include_claim)

    def create_offer(self, node_id, client_user_id, offered_price_egp):
        node = self._require_node(node_id)
        if node["status"] != "online":
            raise ConflictError("node is not accepting offers")
        self._require_user(client_user_id)
        if int(client_user_id) == int(node["host_user_id"]):
            raise ValidationError("a host cannot negotiate with itself")
        try:
            price = int(offered_price_egp)
        except (TypeError, ValueError) as exc:
            raise ValidationError("offered_price_egp must be an integer") from exc
        if price <= 0:
            raise ValidationError("offered_price_egp must be positive")
        deal = self.db.create_deal(node_id, client_user_id, price)
        return self.deal_view(deal)

    def counter_offer(self, deal_id, host_user_id, price_egp):
        deal = self._require_deal(deal_id)
        node = self._require_node(deal["node_id"])
        if int(host_user_id) != int(node["host_user_id"]):
            raise ValidationError("only the node host can counter an offer")
        if deal["status"] != "pending":
            raise ConflictError("only a pending offer can be countered")
        try:
            price = int(price_egp)
        except (TypeError, ValueError) as exc:
            raise ValidationError("counter price must be an integer") from exc
        if price <= 0:
            raise ValidationError("counter price must be positive")
        deal = self.db.update_deal(
            deal_id, offered_price_egp=price, status="countered"
        )
        return self.deal_view(deal)

    def _actor_for_deal(self, deal, user_id):
        node = self._require_node(deal["node_id"])
        if deal["status"] == "pending":
            if int(user_id) != int(node["host_user_id"]):
                raise ValidationError("the host must answer a pending offer")
        elif deal["status"] == "countered":
            if int(user_id) != int(deal["client_user_id"]):
                raise ValidationError("the client must answer a counter-offer")
        else:
            raise ConflictError(f"deal is already {deal['status']}")
        return node

    def accept_deal(self, deal_id, user_id):
        deal = self._require_deal(deal_id)
        node = self._actor_for_deal(deal, user_id)
        self.auth.require_eligible(user_id)
        deal = self.db.update_deal(deal_id, status="accepted")
        return self.deal_view(deal)

    def reject_deal(self, deal_id, user_id):
        deal = self._require_deal(deal_id)
        self._actor_for_deal(deal, user_id)
        deal = self.db.update_deal(deal_id, status="rejected")
        return self.deal_view(deal)

    def activate_deal(self, deal_id, host_user_id):
        deal = self._require_deal(deal_id)
        node = self._require_node(deal["node_id"])
        if int(host_user_id) != int(node["host_user_id"]):
            raise ValidationError("only the node host can activate a deal")
        self.auth.require_eligible(host_user_id)
        if deal["status"] != "paid":
            raise ConflictError("deal must be paid before activation")
        deal = self.db.update_deal(deal_id, status="active")
        self.db.set_node_status(node["id"], "rented")
        return self.deal_view(deal)
