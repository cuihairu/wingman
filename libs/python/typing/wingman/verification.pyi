from __future__ import annotations

def totp(secret: str, digits: int = ..., period: int = ...) -> str:
	"""TOTP one-time code (Base32 secret; digits and period are configurable)."""
def steam_guard(secret: str) -> str:
	"""Steam-style 5-digit one-time code (camelCase form: steamGuard)."""
def verify(secret: str, code: str, digits: int = ..., period: int = ..., window: int = ...) -> bool:
	"""Verify a one-time code; window is the allowed period offset."""
def remaining(period: int = ...) -> int:
	"""Seconds remaining in the current period."""
