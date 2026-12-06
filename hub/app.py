"""Minimal stdlib HTTP server and REST API for the Servea hub."""

from __future__ import annotations

import argparse
import json
import mimetypes
import os
import posixpath
import sys
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from . import __version__
from .auth import AuthService
from .db import HubDB
from .errors import ForbiddenError, HubError, ValidationError
from .market import MarketService
from .payments import ClaimIssuer, PaymentService


class HubApp:
    def __init__(self, db, auth, market, payments, static_dir=None,
                 dev_mode=False):
        self.db = db
        self.auth = auth
        self.market = market
        self.payments = payments
        self.static_dir = static_dir or os.path.join(
            os.path.dirname(os.path.abspath(__file__)), "static"
        )
        self.dev_mode = dev_mode

    @classmethod
    def from_config(cls, db_path=":memory:", claim_bin=None,
                    claim_state_dir=None, dev_mode=False):
        db = HubDB(db_path)
        auth = AuthService(db)
        market = MarketService(db, auth)
        claim_issuer = ClaimIssuer(
            binary=claim_bin, state_dir=claim_state_dir
        )
        payments = PaymentService(db, market, auth, claim_issuer=claim_issuer)
        return cls(db, auth, market, payments, dev_mode=dev_mode)

    def close(self):
        self.db.close()


class HubHTTPServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def __init__(self, server_address, app):
        self.app = app
        super().__init__(server_address, HubHandler)


class HubHandler(BaseHTTPRequestHandler):
    server_version = "ServeaHub/" + __version__

    # --------------------------------------------------------------- helpers
    def _cors_headers(self):
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header(
            "Access-Control-Allow-Headers",
            "Content-Type, X-User-Id, X-Mock-Signature, "
            "X-Kashier-Signature, X-Paymob-Signature",
        )
        self.send_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS")

    def _send_json(self, status, payload):
        body = json.dumps(payload, sort_keys=True).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self._cors_headers()
        self.end_headers()
        self.wfile.write(body)

    def _send_error(self, error):
        if isinstance(error, HubError):
            self._send_json(error.status, {"ok": False, "error": error.to_dict()})
            return
        self._send_json(500, {
            "ok": False,
            "error": {"code": "internal_error", "message": "internal error"},
        })

    def _read_body(self):
        length = int(self.headers.get("Content-Length", "0") or "0")
        return self.rfile.read(length) if length else b""

    @staticmethod
    def _query(path):
        return urllib.parse.parse_qs(urllib.parse.urlparse(path).query)

    @staticmethod
    def _first(query, key, default=None):
        values = query.get(key)
        return values[0] if values else default

    def _user_id(self, payload=None, query=None, field="user_id"):
        value = None
        if payload:
            value = payload.get(field) or payload.get("user_id")
        if value is None:
            value = self.headers.get("X-User-Id")
        if value is None and query:
            value = self._first(query, field) or self._first(query, "user_id")
        if value is None:
            raise ValidationError(f"{field} is required")
        try:
            return int(value)
        except (TypeError, ValueError) as exc:
            raise ValidationError(f"{field} must be an integer") from exc

    @staticmethod
    def _parts(path):
        return [part for part in path.split("/") if part]

    # ---------------------------------------------------------------- routing
    def do_OPTIONS(self):
        self.send_response(204)
        self._cors_headers()
        self.end_headers()

    def do_GET(self):
        try:
            path = urllib.parse.urlparse(self.path).path
            parts = self._parts(path)
            if parts and parts[0] == "api":
                self._api_get(parts, self._query(self.path))
            else:
                self._serve_static(path)
        except HubError as exc:
            self._send_error(exc)
        except Exception as exc:  # pragma: no cover - defensive boundary
            print(f"hub GET error: {exc}", file=sys.stderr)
            self._send_error(exc)

    def do_POST(self):
        try:
            path = urllib.parse.urlparse(self.path).path
            parts = self._parts(path)
            if not parts or parts[0] != "api":
                raise ValidationError("unknown endpoint")
            self._api_post(parts, self._read_body(), self._query(self.path))
        except HubError as exc:
            self._send_error(exc)
        except Exception as exc:  # pragma: no cover - defensive boundary
            print(f"hub POST error: {exc}", file=sys.stderr)
            self._send_error(exc)

    # -------------------------------------------------------------------- API
    def _api_get(self, parts, query):
        app = self.server.app
        if parts == ["api", "health"]:
            self._send_json(200, {
                "ok": True,
                "service": "servea-hub",
                "version": __version__,
                "dev_mode": app.dev_mode,
            })
            return
        if parts == ["api", "nodes"]:
            status = self._first(query, "status", "online")
            self._send_json(200, {
                "ok": True,
                "nodes": app.market.list_nodes(status=status),
            })
            return
        if len(parts) == 3 and parts[:2] == ["api", "nodes"]:
            self._send_json(200, {
                "ok": True,
                "node": app.market.get_node(int(parts[2])),
            })
            return
        if len(parts) == 3 and parts[:2] == ["api", "deals"]:
            include_claim = self._first(query, "include_claim", "0") == "1"
            if include_claim:
                user_id = self._user_id(query=query)
                deal = app.market.get_deal(int(parts[2]))
                if int(user_id) != int(deal["client_user_id"]):
                    raise ForbiddenError("only the client can view the claim token")
                app.auth.require_eligible(user_id)
                deal = app.market.get_deal(int(parts[2]), include_claim=True)
            else:
                deal = app.market.get_deal(int(parts[2]))
            self._send_json(200, {"ok": True, "deal": deal})
            return
        if len(parts) == 4 and parts[:2] == ["api", "deals"] and parts[3] == "claim":
            user_id = self._user_id(query=query)
            self._send_json(200, {
                "ok": True,
                "claim": app.payments.get_claim(int(parts[2]), user_id),
            })
            return
        if parts == ["api", "auth", "me"]:
            user_id = self._user_id(query=query)
            self._send_json(200, {
                "ok": True,
                "user": app.auth.get_user(user_id),
            })
            return
        raise ValidationError("unknown endpoint")

    def _api_post(self, parts, raw, query):
        app = self.server.app
        if len(parts) >= 4 and parts[:3] == ["api", "payments", "webhook"]:
            provider = parts[3]
            result = app.payments.handle_webhook(provider, self.headers, raw)
            self._send_json(200, {"ok": True, **result})
            return

        payload = self._read_json_from_raw(raw)
        if parts == ["api", "auth", "oauth"]:
            user = app.auth.oauth_login(
                payload.get("provider", "mock"),
                payload.get("code", ""),
                payload.get("redirect_uri"),
            )
            self._send_json(200, {"ok": True, "user": user})
            return
        if parts == ["api", "auth", "phone", "request"]:
            user_id = self._user_id(payload)
            code = app.auth.request_phone_code(user_id, payload.get("phone"))
            self._send_json(200, {
                "ok": True,
                "user_id": user_id,
                "code": code,
                "expires_in": 600,
            })
            return
        if parts == ["api", "auth", "phone", "verify"]:
            user_id = self._user_id(payload)
            user = app.auth.verify_phone_code(user_id, payload.get("code"))
            self._send_json(200, {"ok": True, "user": user})
            return
        if parts == ["api", "auth", "totp", "setup"]:
            user_id = self._user_id(payload)
            self._send_json(200, {"ok": True, **app.auth.setup_totp(user_id)})
            return
        if parts == ["api", "auth", "totp", "confirm"]:
            user_id = self._user_id(payload)
            user = app.auth.confirm_totp(user_id, payload.get("code"))
            self._send_json(200, {"ok": True, "user": user})
            return
        if parts == ["api", "nodes"]:
            host_user_id = self._user_id(payload, field="host_user_id")
            bench = payload.get("bench", payload.get("bench_json"))
            node = app.market.register_node(
                host_user_id,
                payload.get("tier", "p2p"),
                bench,
                payload.get("asking_price_egp"),
                payload.get("relay_subdomain"),
            )
            self._send_json(201, {"ok": True, "node": node})
            return
        if len(parts) == 4 and parts[:2] == ["api", "nodes"] and parts[3] == "offers":
            client_id = self._user_id(payload, field="client_user_id")
            deal = app.market.create_offer(
                int(parts[2]), client_id, payload.get("offered_price_egp")
            )
            self._send_json(201, {"ok": True, "deal": deal})
            return
        if len(parts) == 4 and parts[:2] == ["api", "deals"]:
            deal_id = int(parts[2])
            action = parts[3]
            if action == "counter":
                host_id = self._user_id(payload, field="host_user_id")
                price = payload.get("price_egp", payload.get("offered_price_egp"))
                deal = app.market.counter_offer(deal_id, host_id, price)
                self._send_json(200, {"ok": True, "deal": deal})
                return
            if action == "accept":
                user_id = self._user_id(payload)
                deal = app.market.accept_deal(deal_id, user_id)
                self._send_json(200, {"ok": True, "deal": deal})
                return
            if action == "reject":
                user_id = self._user_id(payload)
                deal = app.market.reject_deal(deal_id, user_id)
                self._send_json(200, {"ok": True, "deal": deal})
                return
            if action == "checkout":
                user_id = self._user_id(payload, field="client_user_id")
                session = app.payments.create_checkout(
                    deal_id,
                    user_id,
                    payload.get("provider", "mock"),
                    payload.get("method", "vodafone_cash"),
                    payload.get("return_url"),
                )
                self._send_json(201, {"ok": True, "checkout": session})
                return
            if action == "activate":
                host_id = self._user_id(payload, field="host_user_id")
                deal = app.market.activate_deal(deal_id, host_id)
                self._send_json(200, {"ok": True, "deal": deal})
                return
        if parts == ["api", "dev", "pay"]:
            if not app.dev_mode:
                raise ValidationError("developer payment endpoint is disabled")
            result = app.payments.dev_pay(payload.get("session_id", ""))
            self._send_json(200, {"ok": True, **result})
            return
        raise ValidationError("unknown endpoint")

    @staticmethod
    def _read_json_from_raw(raw):
        if not raw:
            return {}
        try:
            data = json.loads(raw.decode("utf-8"))
        except (ValueError, UnicodeDecodeError) as exc:
            raise ValidationError("request body must be valid JSON") from exc
        if not isinstance(data, dict):
            raise ValidationError("request body must be a JSON object")
        return data

    # ---------------------------------------------------------------- static
    def _serve_static(self, path):
        if path in ("", "/"):
            relative = "index.html"
        elif path.startswith("/static/"):
            relative = path[len("/static/"):]
        else:
            relative = path.lstrip("/")
        relative = posixpath.normpath(relative)
        if relative.startswith("..") or os.path.isabs(relative):
            self._send_json(404, {"ok": False, "error": {"code": "not_found", "message": "not found"}})
            return
        static_root = os.path.realpath(self.server.app.static_dir)
        full_path = os.path.realpath(os.path.join(static_root, relative))
        if not full_path.startswith(static_root + os.sep) and full_path != static_root:
            self._send_json(404, {"ok": False, "error": {"code": "not_found", "message": "not found"}})
            return
        if not os.path.isfile(full_path):
            self._send_json(404, {"ok": False, "error": {"code": "not_found", "message": "not found"}})
            return
        content_type = mimetypes.guess_type(full_path)[0] or "application/octet-stream"
        with open(full_path, "rb") as handle:
            body = handle.read()
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-cache")
        self._cors_headers()
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, fmt, *args):
        if os.environ.get("HUB_HTTP_LOG", "") == "1":
            super().log_message(fmt, *args)


def create_server(host="127.0.0.1", port=8000, db_path=":memory:",
                  claim_bin=None, claim_state_dir=None, dev_mode=False):
    app = HubApp.from_config(
        db_path=db_path,
        claim_bin=claim_bin,
        claim_state_dir=claim_state_dir,
        dev_mode=dev_mode,
    )
    return HubHTTPServer((host, port), app)


def main(argv=None):
    parser = argparse.ArgumentParser(description="Servea Hub marketplace server")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8000)
    parser.add_argument("--db", default="hub/servea-hub.db")
    parser.add_argument("--claim-bin", default=None)
    parser.add_argument("--claim-state-dir", default=None)
    parser.add_argument("--dev", action="store_true", help="enable mock payment endpoint")
    args = parser.parse_args(argv)

    server = create_server(
        args.host, args.port, args.db, args.claim_bin,
        args.claim_state_dir, args.dev,
    )
    print(f"Servea Hub listening on http://{args.host}:{server.server_port}")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
        server.app.close()


if __name__ == "__main__":
    main()
