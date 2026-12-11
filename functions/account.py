"""Account deletion for the delete_account Cloud Function (wired up in
main.py). Google Play requires that users can delete their account, and the
data tied to it, from inside the app.

Deletes everything stored under the caller's uid:
  - the Firebase Auth user;
  - the cloud backup: Storage backups/{uid}/ and Firestore backups/{uid};
  - the old per-uid AI generation counters: usage/{uid} and its
    months/ruleMonths;
  - report counters: reportCounts/{uid} and its days;
  - every document in "reports" filed by this uid.

The current AI generation counters (aiUsage, see quota.py) are kept on
purpose: they're keyed by a hash of the Google account, hold only a
count, and expire on their own when the month ends. Deleting them would
let anyone reset their monthly AI limit by deleting and recreating the
account. The deletion page (public/delete-account.html) says so.

The Auth user goes first. Once it's gone, set_backup refuses writes from
this uid's still-unexpired ID tokens (it checks for revoked or deleted
users on writes), so a backup sync that was already under way can't put
files back after they're deleted here. The ID token itself still verifies
here, so if a later step fails the app can simply call again; every step
is safe to repeat.
"""

from firebase_admin import auth, firestore, storage
from firebase_functions import https_fn

import backup


def _delete_data(uid: str) -> None:
    bucket = storage.bucket()
    for blob in bucket.list_blobs(prefix=f"backups/{uid}/"):
        blob.delete()

    db = firestore.client()
    db.collection("backups").document(uid).delete()
    # recursive_delete also removes the per-month/per-day subcollections,
    # which a plain document delete would leave behind.
    db.recursive_delete(db.collection("usage").document(uid))
    db.recursive_delete(db.collection("reportCounts").document(uid))
    for doc in db.collection("reports").where(filter=firestore.FieldFilter("uid", "==", uid)).stream():
        doc.reference.delete()


def handle_delete_account(req: https_fn.Request) -> https_fn.Response:
    if req.method != "POST":
        return backup._error("bad_request", "Method not allowed", 405)
    auth_header = req.headers.get("Authorization", "")
    if not auth_header.startswith("Bearer "):
        return backup._error("unauthorized", "Missing bearer token", 401)
    try:
        uid = auth.verify_id_token(auth_header[len("Bearer "):])["uid"]
    except Exception:  # noqa: BLE001
        return backup._error("unauthorized", "Invalid or expired token", 401)

    try:
        auth.delete_user(uid)
    except auth.UserNotFoundError:
        pass  # already deleted by an earlier, partly failed call

    try:
        _delete_data(uid)
    except Exception as e:  # noqa: BLE001
        print(f"delete_account: data deletion failed: {e!r}")
        return backup._error("internal", "Couldn't delete all data, please try again", 500)

    print("delete_account: account deleted")
    return backup._json({"ok": True})
