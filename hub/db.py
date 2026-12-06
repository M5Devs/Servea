"""SQLite storage for the Servea hub.

The hub intentionally uses only the Python standard library.  Timestamps are
stored as UTC ISO-8601 strings so they sort lexicographically and remain easy
to inspect with the sqlite3 shell.
"""

from __future__ import annotations

import sqlite3
import threading
from datetime import datetime, timedelta, timezone

ISO_FORMAT = "%Y-%m-%dT%H:%M:%SZ"


def utcnow():
    return datetime.now(timezone.utc)


def isoformat(value):
    return value.astimezone(timezone.utc).strftime(ISO_FORMAT)


def parse_timestamp(value):
    return datetime.strptime(value, ISO_FORMAT).replace(tzinfo=timezone.utc)


class HubDB:
    """A small, thread-safe wrapper around one SQLite connection."""

    def __init__(self, path=":memory:"):
        self.path = path
        self._lock = threading.RLock()
        self.conn = sqlite3.connect(path, check_same_thread=False)
        self.conn.row_factory = sqlite3.Row
        self.conn.execute("PRAGMA foreign_keys = ON")
        self.conn.execute("PRAGMA busy_timeout = 5000")
        if path != ":memory:":
            self.conn.execute("PRAGMA journal_mode = WAL")
        self.init_schema()

    def close(self):
        with self._lock:
            self.conn.close()

    def init_schema(self):
        schema = """
        CREATE TABLE IF NOT EXISTS users (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            oauth_provider TEXT NOT NULL,
            oauth_id TEXT NOT NULL,
            phone TEXT,
            phone_verified INTEGER NOT NULL DEFAULT 0,
            totp_secret TEXT,
            totp_enabled INTEGER NOT NULL DEFAULT 0,
            created_at TEXT NOT NULL,
            probation_until TEXT NOT NULL,
            phone_code_hash TEXT,
            phone_code_expires_at TEXT,
            UNIQUE (oauth_provider, oauth_id)
        );

        CREATE TABLE IF NOT EXISTS nodes (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            host_user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
            tier TEXT NOT NULL CHECK (tier IN ('p2p', 'do_broker')),
            bench_json TEXT NOT NULL,
            asking_price_egp INTEGER NOT NULL CHECK (asking_price_egp > 0),
            relay_subdomain TEXT,
            status TEXT NOT NULL DEFAULT 'online'
                CHECK (status IN ('online', 'offline', 'rented')),
            created_at TEXT NOT NULL
        );

        CREATE TABLE IF NOT EXISTS deals (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            node_id INTEGER NOT NULL REFERENCES nodes(id) ON DELETE CASCADE,
            client_user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
            offered_price_egp INTEGER NOT NULL CHECK (offered_price_egp > 0),
            status TEXT NOT NULL DEFAULT 'pending'
                CHECK (status IN ('pending', 'countered', 'accepted',
                                  'rejected', 'paid', 'active')),
            escrow_amount_egp INTEGER NOT NULL DEFAULT 0,
            claim_token_issued INTEGER NOT NULL DEFAULT 0,
            claim_token TEXT,
            claim_state_file TEXT,
            claim_expires_at INTEGER,
            created_at TEXT NOT NULL,
            updated_at TEXT NOT NULL
        );

        CREATE TABLE IF NOT EXISTS payments (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            deal_id INTEGER NOT NULL REFERENCES deals(id) ON DELETE CASCADE,
            provider TEXT NOT NULL,
            method TEXT NOT NULL,
            session_id TEXT NOT NULL UNIQUE,
            amount_egp INTEGER NOT NULL CHECK (amount_egp > 0),
            status TEXT NOT NULL DEFAULT 'pending'
                CHECK (status IN ('pending', 'paid', 'failed')),
            created_at TEXT NOT NULL,
            paid_at TEXT
        );

        CREATE INDEX IF NOT EXISTS idx_nodes_status ON nodes(status);
        CREATE INDEX IF NOT EXISTS idx_deals_node ON deals(node_id);
        CREATE INDEX IF NOT EXISTS idx_deals_client ON deals(client_user_id);
        CREATE INDEX IF NOT EXISTS idx_payments_deal ON payments(deal_id);
        """
        with self._lock:
            self.conn.executescript(schema)
            self.conn.commit()

    def _fetchone(self, sql, params=()):
        with self._lock:
            return self.conn.execute(sql, params).fetchone()

    def _fetchall(self, sql, params=()):
        with self._lock:
            return self.conn.execute(sql, params).fetchall()

    def _execute(self, sql, params=()):
        with self._lock:
            cursor = self.conn.execute(sql, params)
            self.conn.commit()
            return cursor

    @staticmethod
    def _row(row):
        return dict(row) if row is not None else None

    # ------------------------------------------------------------------ users
    def create_or_get_user(self, provider, oauth_id, now=None):
        now = now or utcnow()
        existing = self.get_user_by_oauth(provider, oauth_id)
        if existing is not None:
            return existing
        created_at = isoformat(now)
        probation_until = isoformat(now + timedelta(hours=24))
        cursor = self._execute(
            "INSERT INTO users (oauth_provider, oauth_id, created_at, "
            "probation_until) VALUES (?, ?, ?, ?)",
            (provider, str(oauth_id), created_at, probation_until),
        )
        return self.get_user(cursor.lastrowid)

    def get_user(self, user_id):
        return self._row(self._fetchone(
            "SELECT * FROM users WHERE id = ?", (int(user_id),)
        ))

    def get_user_by_oauth(self, provider, oauth_id):
        return self._row(self._fetchone(
            "SELECT * FROM users WHERE oauth_provider = ? AND oauth_id = ?",
            (provider, str(oauth_id)),
        ))

    def set_phone_code(self, user_id, phone, code_hash, expires_at):
        self._execute(
            "UPDATE users SET phone = ?, phone_code_hash = ?, "
            "phone_code_expires_at = ? WHERE id = ?",
            (phone, code_hash, expires_at, int(user_id)),
        )

    def verify_phone(self, user_id):
        self._execute(
            "UPDATE users SET phone_verified = 1, phone_code_hash = NULL, "
            "phone_code_expires_at = NULL WHERE id = ?",
            (int(user_id),),
        )

    def set_totp_secret(self, user_id, secret):
        self._execute(
            "UPDATE users SET totp_secret = ?, totp_enabled = 0 WHERE id = ?",
            (secret, int(user_id)),
        )

    def enable_totp(self, user_id):
        self._execute(
            "UPDATE users SET totp_enabled = 1 WHERE id = ?", (int(user_id),)
        )

    def backdate_user(self, user_id, hours=25):
        """Move a user's creation and probation timestamps into the past."""
        now = utcnow()
        created = now - timedelta(hours=hours)
        probation = created + timedelta(hours=24)
        self._execute(
            "UPDATE users SET created_at = ?, probation_until = ? WHERE id = ?",
            (isoformat(created), isoformat(probation), int(user_id)),
        )

    # ------------------------------------------------------------------ nodes
    def create_node(self, host_user_id, tier, bench_json, asking_price_egp,
                    relay_subdomain=None, status="online", now=None):
        now = now or utcnow()
        cursor = self._execute(
            "INSERT INTO nodes (host_user_id, tier, bench_json, "
            "asking_price_egp, relay_subdomain, status, created_at) "
            "VALUES (?, ?, ?, ?, ?, ?, ?)",
            (int(host_user_id), tier, bench_json, int(asking_price_egp),
             relay_subdomain, status, isoformat(now)),
        )
        return self.get_node(cursor.lastrowid)

    def get_node(self, node_id):
        return self._row(self._fetchone(
            "SELECT * FROM nodes WHERE id = ?", (int(node_id),)
        ))

    def list_nodes(self, status=None):
        if status:
            rows = self._fetchall(
                "SELECT * FROM nodes WHERE status = ? ORDER BY id DESC",
                (status,),
            )
        else:
            rows = self._fetchall("SELECT * FROM nodes ORDER BY id DESC")
        return [dict(row) for row in rows]

    def set_node_status(self, node_id, status):
        self._execute(
            "UPDATE nodes SET status = ? WHERE id = ?",
            (status, int(node_id)),
        )

    # ------------------------------------------------------------------ deals
    def create_deal(self, node_id, client_user_id, offered_price_egp,
                    now=None):
        now = now or utcnow()
        stamp = isoformat(now)
        cursor = self._execute(
            "INSERT INTO deals (node_id, client_user_id, offered_price_egp, "
            "status, created_at, updated_at) VALUES (?, ?, ?, 'pending', ?, ?)",
            (int(node_id), int(client_user_id), int(offered_price_egp),
             stamp, stamp),
        )
        return self.get_deal(cursor.lastrowid)

    def get_deal(self, deal_id):
        return self._row(self._fetchone(
            "SELECT * FROM deals WHERE id = ?", (int(deal_id),)
        ))

    def update_deal(self, deal_id, **fields):
        allowed = {
            "offered_price_egp", "status", "escrow_amount_egp",
            "claim_token_issued", "claim_token", "claim_state_file",
            "claim_expires_at",
        }
        updates = {key: value for key, value in fields.items()
                   if key in allowed}
        if not updates:
            return self.get_deal(deal_id)
        updates["updated_at"] = isoformat(utcnow())
        assignments = ", ".join(f"{key} = ?" for key in updates)
        params = list(updates.values()) + [int(deal_id)]
        self._execute(
            f"UPDATE deals SET {assignments} WHERE id = ?", tuple(params)
        )
        return self.get_deal(deal_id)

    def list_deals_for_user(self, user_id):
        rows = self._fetchall(
            "SELECT * FROM deals WHERE client_user_id = ? ORDER BY id DESC",
            (int(user_id),),
        )
        return [dict(row) for row in rows]

    # --------------------------------------------------------------- payments
    def create_payment(self, deal_id, provider, method, session_id,
                       amount_egp, now=None):
        now = now or utcnow()
        cursor = self._execute(
            "INSERT INTO payments (deal_id, provider, method, session_id, "
            "amount_egp, status, created_at) VALUES (?, ?, ?, ?, ?, 'pending', ?)",
            (int(deal_id), provider, method, session_id, int(amount_egp),
             isoformat(now)),
        )
        return self.get_payment(cursor.lastrowid)

    def get_payment(self, payment_id):
        return self._row(self._fetchone(
            "SELECT * FROM payments WHERE id = ?", (int(payment_id),)
        ))

    def get_payment_by_session(self, session_id):
        return self._row(self._fetchone(
            "SELECT * FROM payments WHERE session_id = ?", (session_id,)
        ))

    def mark_payment_paid(self, session_id, now=None):
        now = now or utcnow()
        self._execute(
            "UPDATE payments SET status = 'paid', paid_at = ? "
            "WHERE session_id = ?",
            (isoformat(now), session_id),
        )
        return self.get_payment_by_session(session_id)
