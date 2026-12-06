"""OAuth, phone verification, TOTP and the 24-hour anti-bot gate."""

from __future__ import annotations

import base64
import hashlib
import hmac
import json
import os
import re
import secrets
import struct
import time
import urllib.error
import urllib.parse
import urllib.request
from dataclasses import dataclass
from datetime import timedelta

from .db import isoformat, parse_timestamp, utcnow
from .errors import NotFoundError, OAuthError, ValidationError, ForbiddenError

PHONE_RE = re.compile(r"^\+?[0-9]{8,15}$")
TOTP_STEP = 30
TOTP_DIGITS = 6
PHONE_CODE_TTL = timedelta(minutes=10)


@dataclass
class OAuthIdentity:
    provider: str
    oauth_id: str
    login: str = ""
    email: str = ""
    avatar_url: str = ""
    raw: dict | None = None


class OAuthProvider:
    name = "oauth"

    def authorize_url(self, state, redirect_uri=None):
        raise NotImplementedError

    def exchange_code(self, code, redirect_uri=None):
        raise NotImplementedError


class MockOAuthProvider(OAuthProvider):
    """Deterministic provider used by local development and tests."""

    name = "mock"

    def authorize_url(self, state, redirect_uri=None):
        return f"mock://oauth/authorize?state={urllib.parse.quote(str(state))}"

    def exchange_code(self, code, redirect_uri=None):
        raw = str(code or "").strip()
        if raw.startswith("mock:"):
            raw = raw[5:]
        if not raw:
            raise OAuthError("mock OAuth code must not be empty")
        return OAuthIdentity(
            provider=self.name,
            oauth_id=raw,
            login=raw,
            email=f"{raw}@example.test",
            raw={"mock": True},
        )


def _http_json(request, timeout=15):
    try:
        with urllib.request.urlopen(request, timeout=timeout) as response:
            return json.loads(response.read().decode("utf-8"))
    except (urllib.error.URLError, OSError, ValueError) as exc:
        raise OAuthError(f"OAuth request failed: {exc}") from exc


class GitHubOAuthProvider(OAuthProvider):
    name = "github"

    def __init__(self, client_id=None, client_secret=None):
        self.client_id = client_id or os.environ.get("GITHUB_CLIENT_ID", "")
        self.client_secret = (
            client_secret or os.environ.get("GITHUB_CLIENT_SECRET", "")
        )

    def _configured(self):
        if not self.client_id or not self.client_secret:
            raise OAuthError("GitHub OAuth is not configured")
        return self.client_id, self.client_secret

    def authorize_url(self, state, redirect_uri=None):
        client_id, _ = self._configured()
        query = {
            "client_id": client_id,
            "state": str(state),
            "scope": "read:user user:email",
        }
        if redirect_uri:
            query["redirect_uri"] = redirect_uri
        return "https://github.com/login/oauth/authorize?" + urllib.parse.urlencode(query)

    def exchange_code(self, code, redirect_uri=None):
        client_id, client_secret = self._configured()
        data = {
            "client_id": client_id,
            "client_secret": client_secret,
            "code": str(code),
        }
        if redirect_uri:
            data["redirect_uri"] = redirect_uri
        request = urllib.request.Request(
            "https://github.com/login/oauth/access_token",
            data=urllib.parse.urlencode(data).encode("ascii"),
            headers={
                "Accept": "application/json",
                "User-Agent": "Servea-Hub/0.1",
            },
        )
        token_payload = _http_json(request)
        token = token_payload.get("access_token")
        if not token:
            raise OAuthError("GitHub did not return an access token")
        user_request = urllib.request.Request(
            "https://api.github.com/user",
            headers={
                "Authorization": f"token {token}",
                "Accept": "application/vnd.github+json",
                "User-Agent": "Servea-Hub/0.1",
            },
        )
        profile = _http_json(user_request)
        return OAuthIdentity(
            provider=self.name,
            oauth_id=str(profile.get("id")),
            login=profile.get("login", ""),
            email=profile.get("email") or "",
            avatar_url=profile.get("avatar_url") or "",
            raw=profile,
        )


class GoogleOAuthProvider(OAuthProvider):
    name = "google"

    def __init__(self, client_id=None, client_secret=None):
        self.client_id = client_id or os.environ.get("GOOGLE_CLIENT_ID", "")
        self.client_secret = (
            client_secret or os.environ.get("GOOGLE_CLIENT_SECRET", "")
        )

    def _configured(self):
        if not self.client_id or not self.client_secret:
            raise OAuthError("Google OAuth is not configured")
        return self.client_id, self.client_secret

    def authorize_url(self, state, redirect_uri=None):
        client_id, _ = self._configured()
        query = {
            "client_id": client_id,
            "response_type": "code",
            "scope": "openid email profile",
            "state": str(state),
            "access_type": "offline",
            "prompt": "select_account",
        }
        if redirect_uri:
            query["redirect_uri"] = redirect_uri
        return "https://accounts.google.com/o/oauth2/v2/auth?" + urllib.parse.urlencode(query)

    def exchange_code(self, code, redirect_uri=None):
        client_id, client_secret = self._configured()
        data = {
            "client_id": client_id,
            "client_secret": client_secret,
            "code": str(code),
            "grant_type": "authorization_code",
        }
        if redirect_uri:
            data["redirect_uri"] = redirect_uri
        request = urllib.request.Request(
            "https://oauth2.googleapis.com/token",
            data=urllib.parse.urlencode(data).encode("ascii"),
            headers={"Accept": "application/json"},
        )
        token_payload = _http_json(request)
        token = token_payload.get("access_token")
        if not token:
            raise OAuthError("Google did not return an access token")
        user_request = urllib.request.Request(
            "https://openidconnect.googleapis.com/v1/userinfo",
            headers={
                "Authorization": f"Bearer {token}",
                "Accept": "application/json",
            },
        )
        profile = _http_json(user_request)
        return OAuthIdentity(
            provider=self.name,
            oauth_id=str(profile.get("sub")),
            login=profile.get("name", ""),
            email=profile.get("email", ""),
            avatar_url=profile.get("picture", ""),
            raw=profile,
        )


def default_oauth_providers():
    return {
        "mock": MockOAuthProvider(),
        "github": GitHubOAuthProvider(),
        "google": GoogleOAuthProvider(),
    }


# --------------------------------------------------------------------- TOTP
def _b32decode(secret):
    secret = str(secret).strip().upper()
    padding = "=" * ((8 - len(secret) % 8) % 8)
    try:
        return base64.b32decode(secret + padding, casefold=True)
    except (ValueError, TypeError) as exc:
        raise ValidationError("invalid TOTP secret") from exc


def _hotp(secret, counter, digits=TOTP_DIGITS):
    digest = hmac.new(
        _b32decode(secret), struct.pack(">Q", int(counter)), hashlib.sha1
    ).digest()
    offset = digest[-1] & 0x0F
    value = struct.unpack(">I", digest[offset:offset + 4])[0] & 0x7FFFFFFF
    return str(value % (10 ** digits)).zfill(digits)


def totp(secret, at_time=None, step=TOTP_STEP, digits=TOTP_DIGITS):
    """Return an RFC 6238 TOTP code (HMAC-SHA1)."""
    at_time = time.time() if at_time is None else at_time
    return _hotp(secret, int(at_time) // step, digits)


def verify_totp(secret, code, at_time=None, step=TOTP_STEP, digits=TOTP_DIGITS,
                window=1):
    code = str(code or "").strip()
    if not code:
        return False
    at_time = time.time() if at_time is None else at_time
    for offset in range(-window, window + 1):
        expected = totp(secret, at_time + offset * step, step, digits)
        if hmac.compare_digest(expected, code):
            return True
    return False


def generate_totp_secret(length=20):
    return base64.b32encode(secrets.token_bytes(length)).decode("ascii").rstrip("=")


def provisioning_uri(secret, label, issuer="Servea"):
    query = urllib.parse.urlencode({
        "secret": secret,
        "issuer": issuer,
        "algorithm": "SHA1",
        "digits": TOTP_DIGITS,
        "period": TOTP_STEP,
    })
    return f"otpauth://totp/{urllib.parse.quote(str(label))}?{query}"


class AuthService:
    def __init__(self, db, providers=None, now_fn=None):
        self.db = db
        self.providers = providers or default_oauth_providers()
        self.now_fn = now_fn or utcnow

    def _now(self):
        return self.now_fn()

    def _require_user(self, user_id):
        user = self.db.get_user(user_id)
        if user is None:
            raise NotFoundError("user not found")
        return user

    def oauth_login(self, provider, code, redirect_uri=None):
        provider = str(provider or "").lower()
        handler = self.providers.get(provider)
        if handler is None:
            raise ValidationError(f"unsupported OAuth provider: {provider}")
        identity = handler.exchange_code(code, redirect_uri)
        user = self.db.create_or_get_user(
            provider, identity.oauth_id, now=self._now()
        )
        return self.user_view(user)

    def user_view(self, user):
        eligible, reason = self.is_eligible(user)
        return {
            "id": user["id"],
            "oauth_provider": user["oauth_provider"],
            "oauth_id": user["oauth_id"],
            "phone": user["phone"],
            "phone_verified": bool(user["phone_verified"]),
            "totp_enabled": bool(user["totp_enabled"]),
            "created_at": user["created_at"],
            "probation_until": user["probation_until"],
            "eligible": eligible,
            "eligibility_reason": reason,
            "probation_remaining_seconds": self.probation_remaining_seconds(user),
        }

    def get_user(self, user_id):
        return self.user_view(self._require_user(user_id))

    def request_phone_code(self, user_id, phone):
        self._require_user(user_id)
        phone = re.sub(r"[\s().-]", "", str(phone or ""))
        if not PHONE_RE.match(phone):
            raise ValidationError("phone must contain 8-15 digits, optionally prefixed with +")
        code = f"{secrets.randbelow(1_000_000):06d}"
        digest = hashlib.sha256(code.encode("ascii")).hexdigest()
        expires = isoformat(self._now() + PHONE_CODE_TTL)
        self.db.set_phone_code(user_id, phone, digest, expires)
        return code

    def verify_phone_code(self, user_id, code):
        user = self._require_user(user_id)
        if not user["phone_code_hash"] or not user["phone_code_expires_at"]:
            raise ValidationError("no phone verification is pending")
        if self._now() > parse_timestamp(user["phone_code_expires_at"]):
            raise ValidationError("phone verification code expired")
        digest = hashlib.sha256(str(code or "").encode("ascii")).hexdigest()
        if not hmac.compare_digest(digest, user["phone_code_hash"]):
            raise ValidationError("incorrect phone verification code")
        self.db.verify_phone(user_id)
        return self.get_user(user_id)

    def setup_totp(self, user_id, issuer="Servea"):
        self._require_user(user_id)
        secret = generate_totp_secret()
        self.db.set_totp_secret(user_id, secret)
        return {
            "secret": secret,
            "otpauth_uri": provisioning_uri(secret, f"Servea:{user_id}", issuer),
        }

    def confirm_totp(self, user_id, code):
        user = self._require_user(user_id)
        if not user["totp_secret"]:
            raise ValidationError("TOTP setup has not been started")
        if not verify_totp(user["totp_secret"], code, self._now().timestamp()):
            raise ValidationError("incorrect TOTP code")
        self.db.enable_totp(user_id)
        return self.get_user(user_id)

    def totp_now(self, secret, at_time=None):
        return totp(secret, at_time=self._now().timestamp() if at_time is None else at_time)

    def is_eligible(self, user_or_id, now=None):
        user = user_or_id if isinstance(user_or_id, dict) else self._require_user(user_or_id)
        now = now or self._now()
        if not user["phone_verified"]:
            return False, "phone_unverified"
        if not user["totp_enabled"]:
            return False, "totp_disabled"
        if now < parse_timestamp(user["probation_until"]):
            return False, "probation"
        return True, None

    def probation_remaining_seconds(self, user_or_id, now=None):
        user = user_or_id if isinstance(user_or_id, dict) else self._require_user(user_or_id)
        now = now or self._now()
        remaining = (parse_timestamp(user["probation_until"]) - now).total_seconds()
        return max(0, int(remaining))

    def require_eligible(self, user_id, now=None):
        user = self._require_user(user_id)
        eligible, reason = self.is_eligible(user, now=now)
        if eligible:
            return user
        messages = {
            "phone_unverified": "verify a phone number before finalizing",
            "totp_disabled": "enable TOTP 2FA before finalizing",
            "probation": "the 24-hour anti-bot probation is still active",
        }
        raise ForbiddenError(
            messages.get(reason, "account is not eligible"),
            code="account_not_eligible",
            details={
                "reason": reason,
                "probation_remaining_seconds": self.probation_remaining_seconds(user, now=now),
            },
        )
