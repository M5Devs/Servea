"""Typed errors shared by the Servea hub."""


class HubError(Exception):
    """Base error carrying an HTTP status and a stable machine code."""

    status = 400
    code = "hub_error"

    def __init__(self, message, *, code=None, status=None, details=None):
        super().__init__(message)
        self.message = message
        if code is not None:
            self.code = code
        if status is not None:
            self.status = status
        self.details = details or {}

    def to_dict(self):
        payload = {"code": self.code, "message": self.message}
        if self.details:
            payload["details"] = self.details
        return payload


class ValidationError(HubError):
    status = 400
    code = "invalid_request"


class NotFoundError(HubError):
    status = 404
    code = "not_found"


class ConflictError(HubError):
    status = 409
    code = "conflict"


class ForbiddenError(HubError):
    status = 403
    code = "forbidden"


class UnauthorizedError(HubError):
    status = 401
    code = "unauthorized"


class InvalidSignature(UnauthorizedError):
    code = "invalid_signature"


class OAuthError(UnauthorizedError):
    code = "oauth_failed"


class PaymentError(HubError):
    status = 402
    code = "payment_failed"


class ClaimError(HubError):
    status = 502
    code = "claim_failed"
