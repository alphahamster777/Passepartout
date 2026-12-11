#!/usr/bin/env python3
"""Resets this month's AI generation limits for the given Google accounts.

Run on your own computer, signed in with `gcloud auth login` as a project
owner:

    functions/venv/bin/python functions/reset_usage.py someone@gmail.com other@gmail.com
    functions/venv/bin/python functions/reset_usage.py --dry-run someone@gmail.com
    functions/venv/bin/python functions/reset_usage.py --pro

--pro resets every account in main.py's PRO_EMAILS (the ones with the Pro
limits) as it is in your working copy, so with main_py.patch applied, on its own or together with emails you list.

For each email it looks up the account in Firebase Auth, works out its
counter key the way the server does (quota.account_key, using the
USAGE_HASH_KEY secret), and deletes this month's word-set and rule-set
counters: aiUsage/{key}_{words|rules}_{YYYY-MM}, plus the old per-uid
counters under usage/{uid}, which the server would otherwise start the
month from again. --dry-run shows what it would delete.

An account that was already deleted can't be looked up by email any more;
its counters expire by themselves at the end of the month.
"""

import argparse
import ast
import os
import subprocess
import sys

import google.oauth2.credentials
from firebase_admin import auth, credentials, firestore, initialize_app

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import quota  # noqa: E402

PROJECT = "passepartout-ca98f"


def _gcloud(*args: str) -> str:
    return subprocess.run(["gcloud", *args], check=True, capture_output=True, text=True).stdout.strip()


class _GcloudLogin(credentials.Base):
    """Your `gcloud auth login` session, so no service account key or
    application-default credentials are needed. Good for an hour."""

    def __init__(self):
        self._credential = google.oauth2.credentials.Credentials(
            _gcloud("auth", "print-access-token"), quota_project_id=PROJECT)

    def get_credential(self):
        return self._credential


def _pro_emails() -> list[str]:
    """PRO_EMAILS from main.py, read without importing it (importing would
    start the Cloud Functions app)."""
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "main.py"), encoding="utf-8") as f:
        tree = ast.parse(f.read())
    for node in tree.body:
        if isinstance(node, ast.AnnAssign) and getattr(node.target, "id", None) == "PRO_EMAILS":
            return sorted(ast.literal_eval(node.value))
    raise SystemExit("PRO_EMAILS not found in main.py")


def main() -> int:
    parser = argparse.ArgumentParser(description="Reset this month's AI generation limits for some accounts.")
    parser.add_argument("emails", nargs="*")
    parser.add_argument("--pro", action="store_true", help="also reset every account in main.py's PRO_EMAILS")
    parser.add_argument("--dry-run", action="store_true", help="only show what would be deleted")
    args = parser.parse_args()
    emails = list(dict.fromkeys(args.emails + (_pro_emails() if args.pro else [])))
    if not emails:
        parser.error("give at least one email, or --pro")

    initialize_app(_GcloudLogin(), {"projectId": PROJECT})
    secret = _gcloud("secrets", "versions", "access", "latest", f"--secret={quota.SECRET_NAME}", f"--project={PROJECT}")
    db = firestore.client()

    failed = False
    for email in emails:
        try:
            user = auth.get_user_by_email(email)
        except auth.UserNotFoundError:
            print(f"{email}: no such account (already deleted?), skipped")
            failed = True
            continue
        identities = {p.provider_id: [p.uid] for p in user.provider_data}
        decoded = {"uid": user.uid, "firebase": {"identities": identities}}

        print(f"{email}:")
        for bucket in (quota.WORD_SETS, quota.RULE_SETS):
            counter = quota.Counter(db, decoded, bucket, secret)
            print(f"  {bucket}: {counter.count()} used this month")
            for ref in (counter.ref, counter.legacy_ref):
                if ref.get().exists:
                    print(f"    {'would delete' if args.dry_run else 'deleting'} {ref.path}")
                    if not args.dry_run:
                        ref.delete()
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
