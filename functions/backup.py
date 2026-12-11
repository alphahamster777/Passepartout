"""Cloud backup of a user's sets — lets a reinstall (or a new phone) get back
exactly the word sets, rule sets, libraries, photos and recordings the user
had, keyed by their Firebase Auth uid (Google sign-in is mandatory, so the
uid survives an uninstall).

Layout, per user:
- Cloud Storage  backups/{uid}/index.json   — wordsets.json + rulesets.json
  as the app saves them, with every local media path replaced by a
  "ppbackup:<sha256>.<ext>" reference, plus a {sha256: {size, ext}} table
  (see include/backupIndex.h on the C++ side).
- Cloud Storage  backups/{uid}/media/{sha256} — each photo/recording once,
  content-addressed, so editing a set never re-uploads its pictures and the
  same picture used twice is stored once.
- Firestore      backups/{uid} — {media: {sha256: size}, indexBytes, counts,
  updatedAt}. The source of truth for the quota: everything stored for a
  user (index + media) may not exceed BACKUP_LIMIT_BYTES.

A sync is three steps (CloudBackup::runSync in src/cloudBackup.cpp):
  begin     {keep: {sha256: size}, indexBytes} -> which media is missing.
            Refuses with backup_full if the new snapshot can't fit; otherwise
            drops media the new snapshot no longer references, so space freed
            by deleting a set is available to the upload that follows.
  put_media raw bytes of one file (?hash=), verified against its sha256.
  put_index the index JSON; every media it references must already exist.
Restore is get_index followed by get_media for each file.

Every action is a POST with ?action=... and the same Bearer ID token the
generate functions take. Firestore and Storage rules deny all client access —
only this function (Admin SDK) touches either.
"""

import hashlib
import json
import re

from firebase_admin import auth, firestore, storage
from firebase_functions import https_fn

# Total stored per user: the index plus every media file it references.
BACKUP_LIMIT_BYTES = 100 * 1024 * 1024
# Cloud Functions (2nd gen) caps a request body at 32 MB; stay below it.
MAX_MEDIA_BYTES = 25 * 1024 * 1024
MAX_INDEX_BYTES = 20 * 1024 * 1024

_HASH_RE = re.compile(r"^[0-9a-f]{64}$")
_EXT_RE = re.compile(r"^[a-z0-9]{1,8}$")


def _json(payload: dict, status: int = 200) -> https_fn.Response:
    return https_fn.Response(json.dumps(payload), status=status, content_type="application/json")


def _error(code: str, message: str, status: int, **extra) -> https_fn.Response:
    return _json({"code": code, "error": message, **extra}, status)


# ── Pure quota/planning logic (unit-tested in tests/test_backup.py) ─────────

def used_bytes(media: dict, index_bytes: int) -> int:
    return int(index_bytes) + sum(int(s) for s in media.values())


def plan_begin(media: dict, keep: dict, index_bytes: int, limit: int = BACKUP_LIMIT_BYTES):
    """What a sync starting with snapshot `keep` ({sha256: size}) needs.

    Returns (missing, prune, projected): hashes to upload, hashes stored but
    no longer referenced, and the total the backup will occupy once the sync
    completes. Already-stored files count at their stored size, not the size
    the client claims."""
    missing = sorted(h for h in keep if h not in media)
    prune = sorted(h for h in media if h not in keep)
    projected = int(index_bytes) + sum(int(media[h]) for h in keep if h in media) \
        + sum(int(keep[h]) for h in missing)
    return missing, prune, projected


def valid_keep(raw) -> dict | None:
    if not isinstance(raw, dict):
        return None
    keep = {}
    for h, size in raw.items():
        if not isinstance(h, str) or not _HASH_RE.match(h):
            return None
        if isinstance(size, bool) or not isinstance(size, int) or size < 0 or size > MAX_MEDIA_BYTES:
            return None
        keep[h] = size
    return keep


def index_media(index: dict) -> dict | None:
    """The {sha256: size} table of a parsed index, or None if malformed."""
    media = index.get("media", {})
    if not isinstance(media, dict):
        return None
    out = {}
    for h, info in media.items():
        if not isinstance(h, str) or not _HASH_RE.match(h) or not isinstance(info, dict):
            return None
        ext = info.get("ext", "")
        if not isinstance(ext, str) or not _EXT_RE.match(ext):
            return None
        size = info.get("size")
        if isinstance(size, bool) or not isinstance(size, int) or size < 0:
            return None
        out[h] = size
    return out


# ── Request handling ────────────────────────────────────────────────────────

def _usage_payload(media: dict, index_bytes: int) -> dict:
    return {"usedBytes": used_bytes(media, index_bytes), "limitBytes": BACKUP_LIMIT_BYTES}


def _doc_state(snapshot) -> tuple[dict, int]:
    if not snapshot.exists:
        return {}, 0
    data = snapshot.to_dict() or {}
    return dict(data.get("media") or {}), int(data.get("indexBytes") or 0)


def _media_blob(bucket, uid: str, h: str):
    return bucket.blob(f"backups/{uid}/media/{h}")


def _index_blob(bucket, uid: str):
    return bucket.blob(f"backups/{uid}/index.json")


def _status(uid: str, doc_ref) -> https_fn.Response:
    snapshot = doc_ref.get()
    media, index_bytes = _doc_state(snapshot)
    data = (snapshot.to_dict() or {}) if snapshot.exists else {}
    exists = snapshot.exists and index_bytes > 0
    updated = data.get("updatedAt")
    return _json({
        "exists": exists,
        "updatedAt": updated.isoformat() if exists and hasattr(updated, "isoformat") else "",
        "wordSetCount": int(data.get("wordSetCount") or 0),
        "ruleSetCount": int(data.get("ruleSetCount") or 0),
        **_usage_payload(media, index_bytes),
    })


def _begin(uid: str, db, doc_ref, bucket, body: dict) -> https_fn.Response:
    keep = valid_keep(body.get("keep", {}))
    index_bytes = body.get("indexBytes", 0)
    if keep is None or isinstance(index_bytes, bool) or not isinstance(index_bytes, int) \
            or not 0 <= index_bytes <= MAX_INDEX_BYTES:
        return _error("bad_request", "Malformed snapshot", 400)

    @firestore.transactional
    def run(tx):
        media, stored_index_bytes = _doc_state(doc_ref.get(transaction=tx))
        missing, prune, projected = plan_begin(media, keep, index_bytes)
        if projected > BACKUP_LIMIT_BYTES:
            return None, [], media, stored_index_bytes, projected
        if prune:
            for h in prune:
                media.pop(h, None)
            # Replaces the whole map (a merge would keep the pruned keys).
            # Hashes aren't used as field paths anywhere: one starting with a
            # digit would need backtick-quoting in a "media.<hash>" path.
            tx.update(doc_ref, {"media": media})
        return missing, prune, media, stored_index_bytes, projected

    missing, prune, media, stored_index_bytes, projected = run(db.transaction())
    if missing is None:
        return _error("backup_full", "Backup limit reached", 413, projectedBytes=projected,
                      **_usage_payload(media, stored_index_bytes))
    for h in prune:
        try:
            _media_blob(bucket, uid, h).delete()
        except Exception:  # noqa: BLE001 — already gone is fine; the doc no longer counts it
            pass
    return _json({"missing": missing, "projectedBytes": projected, **_usage_payload(media, stored_index_bytes)})


def _put_media(uid: str, db, doc_ref, bucket, req: https_fn.Request) -> https_fn.Response:
    h = req.args.get("hash", "")
    if not _HASH_RE.match(h):
        return _error("bad_request", "Bad hash", 400)
    data = req.get_data(cache=False) or b""
    if len(data) > MAX_MEDIA_BYTES:
        return _error("file_too_large", "File too large", 413)
    if hashlib.sha256(data).hexdigest() != h:
        return _error("bad_request", "Content does not match hash", 400)
    size = len(data)

    @firestore.transactional
    def reserve(tx):
        media, index_bytes = _doc_state(doc_ref.get(transaction=tx))
        if h in media:
            return "exists", media, index_bytes
        if used_bytes(media, index_bytes) + size > BACKUP_LIMIT_BYTES:
            return "full", media, index_bytes
        media[h] = size
        tx.set(doc_ref, {"media": {h: size}}, merge=True)
        return "reserved", media, index_bytes

    outcome, media, index_bytes = reserve(db.transaction())
    if outcome == "full":
        return _error("backup_full", "Backup limit reached", 413, **_usage_payload(media, index_bytes))
    if outcome == "reserved":
        try:
            _media_blob(bucket, uid, h).upload_from_string(data, content_type="application/octet-stream")
        except Exception as exc:  # noqa: BLE001
            print(f"Backup media upload failed: {type(exc).__name__}")
            _release(db, doc_ref, h)
            return _error("storage_failed", "Couldn't store the file", 502)
    return _json(_usage_payload(media, index_bytes))


def _release(db, doc_ref, h: str) -> None:
    """Undoes reserve() in _put_media after a failed upload."""
    @firestore.transactional
    def run(tx):
        media, _ = _doc_state(doc_ref.get(transaction=tx))
        if media.pop(h, None) is not None:
            tx.update(doc_ref, {"media": media})

    run(db.transaction())


def _put_index(uid: str, doc_ref, bucket, req: https_fn.Request) -> https_fn.Response:
    raw = req.get_data(cache=False) or b""
    if len(raw) > MAX_INDEX_BYTES:
        return _error("file_too_large", "Index too large", 413)
    try:
        index = json.loads(raw)
    except ValueError:
        index = None
    if not isinstance(index, dict) or not isinstance(index.get("words"), dict) \
            or not isinstance(index.get("rules"), dict):
        return _error("bad_request", "Malformed index", 400)
    referenced = index_media(index)
    if referenced is None:
        return _error("bad_request", "Malformed media table", 400)

    media, _ = _doc_state(doc_ref.get())
    absent = [h for h in referenced if h not in media]
    if absent:
        return _error("missing_media", "Upload the media first", 409, missing=absent)
    if used_bytes({h: media[h] for h in referenced}, len(raw)) > BACKUP_LIMIT_BYTES:
        return _error("backup_full", "Backup limit reached", 413, **_usage_payload(media, len(raw)))

    try:
        _index_blob(bucket, uid).upload_from_string(raw, content_type="application/json")
    except Exception as exc:  # noqa: BLE001
        print(f"Backup index upload failed: {type(exc).__name__}")
        return _error("storage_failed", "Couldn't store the backup", 502)

    word_sets = index["words"].get("sets", [])
    rule_sets = index["rules"].get("sets", [])
    doc_ref.set({
        "indexBytes": len(raw),
        "wordSetCount": len(word_sets) if isinstance(word_sets, list) else 0,
        "ruleSetCount": len(rule_sets) if isinstance(rule_sets, list) else 0,
        "updatedAt": firestore.SERVER_TIMESTAMP,
    }, merge=True)
    return _json(_usage_payload(media, len(raw)))


def _get_index(uid: str, bucket) -> https_fn.Response:
    blob = _index_blob(bucket, uid)
    if not blob.exists():
        return _error("no_backup", "No backup", 404)
    return https_fn.Response(blob.download_as_bytes(), status=200, content_type="application/json")


def _get_media(uid: str, bucket, req: https_fn.Request) -> https_fn.Response:
    h = req.args.get("hash", "")
    if not _HASH_RE.match(h):
        return _error("bad_request", "Bad hash", 400)
    blob = _media_blob(bucket, uid, h)
    if not blob.exists():
        return _error("not_found", "No such file", 404)
    return https_fn.Response(blob.download_as_bytes(), status=200, content_type="application/octet-stream")


def _delete_all(uid: str, doc_ref, bucket) -> https_fn.Response:
    for blob in bucket.list_blobs(prefix=f"backups/{uid}/"):
        try:
            blob.delete()
        except Exception:  # noqa: BLE001
            pass
    doc_ref.delete()
    return _json({"exists": False, "usedBytes": 0, "limitBytes": BACKUP_LIMIT_BYTES})


def handle_backup(req: https_fn.Request) -> https_fn.Response:
    if req.method != "POST":
        return _error("bad_request", "Method not allowed", 405)
    auth_header = req.headers.get("Authorization", "")
    if not auth_header.startswith("Bearer "):
        return _error("unauthorized", "Missing bearer token", 401)
    action = req.args.get("action", "")
    # Writes also check that the account still exists: after delete_account
    # (account.py), the deleted user's ID tokens stay valid for up to an
    # hour, and a sync still in progress must not re-create the backup.
    try:
        uid = auth.verify_id_token(auth_header[len("Bearer "):],
                                   check_revoked=action in ("begin", "put_media", "put_index"))["uid"]
    except Exception:  # noqa: BLE001
        return _error("unauthorized", "Invalid or expired token", 401)

    db = firestore.client()
    doc_ref = db.collection("backups").document(uid)
    bucket = storage.bucket()

    if action == "status":
        return _status(uid, doc_ref)
    if action == "begin":
        return _begin(uid, db, doc_ref, bucket, req.get_json(silent=True) or {})
    if action == "put_media":
        return _put_media(uid, db, doc_ref, bucket, req)
    if action == "put_index":
        return _put_index(uid, doc_ref, bucket, req)
    if action == "get_index":
        return _get_index(uid, bucket)
    if action == "get_media":
        return _get_media(uid, bucket, req)
    if action == "delete":
        return _delete_all(uid, doc_ref, bucket)
    return _error("bad_request", "Unknown action", 400)
