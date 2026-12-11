"""Monthly AI generation counters, kept per sign-in account rather than per
Firebase uid, so deleting the account doesn't reset them.

Deleting the account (account.py) deletes the Firebase user. Signing in
again with the same Google account creates a new uid, but the Google
account's own ID, which every ID token carries under
firebase.identities["google.com"], stays the same. Counters are stored
under an HMAC of that ID with a server-only secret (USAGE_HASH_KEY), so a
stored key can't be traced back to a Google account without the secret.

Each counter is one document, aiUsage/{key}_{bucket}_{YYYY-MM}:
{count, updatedAt, expireAt}. The documents hold nothing else (no uid, no
email) and aren't deleted with the account. A Firestore TTL policy on
aiUsage.expireAt deletes each one after its month ends.

Counters used to be stored at usage/{uid}/months|ruleMonths/{YYYY-MM}.
For a month that started before the switch, a new counter starts from the
old one's count, so the switch doesn't hand out a fresh allowance.
"""

import hashlib
import hmac
from datetime import datetime, timezone

SECRET_NAME = "USAGE_HASH_KEY"

# bucket -> the legacy per-uid subcollection it replaces.
WORD_SETS = "words"
RULE_SETS = "rules"
_LEGACY_SUBCOLLECTION = {WORD_SETS: "months", RULE_SETS: "ruleMonths"}

# Sign-in providers whose account ID survives deleting the Firebase user.
# Apple is listed for when Apple sign-in is added.
_PROVIDERS = ("google.com", "apple.com")


def account_key(decoded: dict, secret: str) -> str:
    identities = (decoded.get("firebase") or {}).get("identities") or {}
    subject = f"uid:{decoded['uid']}"
    for provider in _PROVIDERS:
        ids = identities.get(provider) or []
        if ids:
            subject = f"{provider}:{ids[0]}"
            break
    return hmac.new(secret.encode(), subject.encode(), hashlib.sha256).hexdigest()


def month_key(now: datetime | None = None) -> str:
    return (now or datetime.now(timezone.utc)).strftime("%Y-%m")


def month_end(now: datetime | None = None) -> datetime:
    """Midnight UTC on the 1st of next month, when a new count starts."""
    now = now or datetime.now(timezone.utc)
    if now.month == 12:
        return datetime(now.year + 1, 1, 1, tzinfo=timezone.utc)
    return datetime(now.year, now.month + 1, 1, tzinfo=timezone.utc)


class Counter:
    """One account's counter for one bucket in the current month."""

    def __init__(self, db, decoded: dict, bucket: str, secret: str, now: datetime | None = None):
        month = month_key(now)
        self._expire_at = month_end(now)
        self.ref = db.collection("aiUsage").document(f"{account_key(decoded, secret)}_{bucket}_{month}")
        self._legacy_ref = db.document(f"usage/{decoded['uid']}/{_LEGACY_SUBCOLLECTION[bucket]}/{month}")

    def count(self, transaction=None) -> int:
        snapshot = self.ref.get(transaction=transaction)
        if snapshot.exists:
            return int((snapshot.to_dict() or {}).get("count", 0))
        legacy = self._legacy_ref.get(transaction=transaction)
        return int((legacy.to_dict() or {}).get("count", 0)) if legacy.exists else 0

    def store(self, transaction, count: int, timestamp) -> None:
        transaction.set(self.ref, {"count": count, "updatedAt": timestamp, "expireAt": self._expire_at})
