#!/usr/bin/env python3
"""Tests functions/backup.py: the sync/restore protocol and the per-user
size limit, against in-memory stand-ins for Firestore and Cloud Storage
(firebase_admin / firebase_functions are stubbed out, so this runs without
the Cloud Functions venv or credentials)."""

import copy
import hashlib
import json
import os
import sys
import types
import unittest
from datetime import datetime, timezone
from unittest import mock

FUNCTIONS_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "functions")
for _name in ("firebase_admin", "firebase_functions", "requests"):
    sys.modules.setdefault(_name, mock.MagicMock(name=_name))
sys.path.insert(0, FUNCTIONS_DIR)
import account  # noqa: E402
import backup  # noqa: E402
import quota  # noqa: E402


# ── Fakes ───────────────────────────────────────────────────────────────────

class Response:
    def __init__(self, body, status=200, content_type=None):
        self.body, self.status, self.content_type = body, status, content_type

    def json(self):
        return json.loads(self.body)


def _merge(dst, src):
    for k, v in src.items():
        if isinstance(v, dict) and isinstance(dst.get(k), dict):
            _merge(dst[k], v)
        else:
            dst[k] = copy.deepcopy(v)


class Snapshot:
    def __init__(self, data):
        self._data = copy.deepcopy(data)
        self.exists = data is not None

    def to_dict(self):
        return copy.deepcopy(self._data)


class DocRef:
    def __init__(self):
        self.data = None

    def get(self, transaction=None):
        return Snapshot(self.data)

    def set(self, data, merge=False):
        if merge and self.data is not None:
            _merge(self.data, data)
        else:
            self.data = copy.deepcopy(data)

    def update(self, data):
        assert self.data is not None, "update() on a missing document"
        for k, v in data.items():
            assert "." not in k, "field paths aren't used (hashes would need quoting)"
            self.data[k] = copy.deepcopy(v)

    def delete(self):
        self.data = None


class Tx:
    def set(self, ref, data, merge=False):
        ref.set(data, merge)

    def update(self, ref, data):
        ref.update(data)


class DB:
    def __init__(self):
        self.docs = {}
        self.recursively_deleted = []

    def collection(self, name):
        db = self

        class Coll:
            def document(self, doc_id):
                return db.docs.setdefault((name, doc_id), DocRef())

            def where(self, filter):
                field, op, value = filter
                assert op == "=="
                matches = [types.SimpleNamespace(reference=ref) for (coll, _), ref in db.docs.items()
                           if coll == name and ref.data is not None and ref.data.get(field) == value]
                return types.SimpleNamespace(stream=lambda: iter(matches))
        return Coll()

    def transaction(self):
        return Tx()

    def document(self, path):
        return self.docs.setdefault(("path", path), DocRef())

    def recursive_delete(self, ref):
        # The real one also deletes subcollections; here only that it was
        # called on the right document matters.
        ref.delete()
        self.recursively_deleted.append(ref)


class Blob:
    def __init__(self, bucket, name):
        self.bucket, self.name = bucket, name

    def upload_from_string(self, data, content_type=None):
        if self.bucket.fail_uploads:
            raise RuntimeError("storage down")
        self.bucket.blobs[self.name] = bytes(data)

    def exists(self):
        return self.name in self.bucket.blobs

    def download_as_bytes(self):
        return self.bucket.blobs[self.name]

    def delete(self):
        del self.bucket.blobs[self.name]


class Bucket:
    def __init__(self):
        self.blobs = {}
        self.fail_uploads = False

    def blob(self, name):
        return Blob(self, name)

    def list_blobs(self, prefix=""):
        return [Blob(self, n) for n in list(self.blobs) if n.startswith(prefix)]


class Request:
    def __init__(self, action, body=b"", token="good-alice", **args):
        self.method = "POST"
        self.headers = {"Authorization": f"Bearer {token}"} if token else {}
        self.args = {"action": action, **args}
        self._body = body if isinstance(body, bytes) else json.dumps(body).encode()

    def get_data(self, cache=True):
        return self._body

    def get_json(self, silent=False):
        try:
            return json.loads(self._body)
        except ValueError:
            return None


# Users deleted with delete_account: their tokens still verify, except
# when check_revoked asks Auth whether the user still exists.
deleted_uids = set()


def verify_id_token(token, check_revoked=False):
    if not token.startswith("good-"):
        raise ValueError("bad token")
    uid = token[len("good-"):]
    if check_revoked and uid in deleted_uids:
        raise ValueError("user not found")
    return {"uid": uid}


class UserNotFoundError(Exception):
    pass


def delete_user(uid):
    if uid in deleted_uids:
        raise UserNotFoundError(uid)
    deleted_uids.add(uid)


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def index_for(media: dict[bytes, str], word_sets=1, rule_sets=0) -> bytes:
    return json.dumps({
        "format": 1,
        "words": {"version": 2, "sets": [{"name": f"s{i}", "words": []} for i in range(word_sets)], "order": {}},
        "rules": {"version": 1, "sets": [{"name": f"r{i}"} for i in range(rule_sets)]},
        "media": {sha(d): {"size": len(d), "ext": ext} for d, ext in media.items()},
    }).encode()


class BackupTest(unittest.TestCase):
    def setUp(self):
        self.db, self.bucket = DB(), Bucket()
        deleted_uids.clear()
        fake_firestore = types.SimpleNamespace(
            client=lambda: self.db,
            transactional=lambda fn: fn,
            SERVER_TIMESTAMP=datetime(2026, 12, 1, tzinfo=timezone.utc),
            FieldFilter=lambda field, op, value: (field, op, value),
        )
        fake_storage = types.SimpleNamespace(bucket=lambda: self.bucket)
        fake_auth = types.SimpleNamespace(verify_id_token=verify_id_token, delete_user=delete_user,
                                          UserNotFoundError=UserNotFoundError)
        patches = [
            mock.patch.object(module, attr, fake)
            for module in (backup, account)
            for attr, fake in (("firestore", fake_firestore), ("storage", fake_storage), ("auth", fake_auth))
        ] + [mock.patch.object(backup, "https_fn", types.SimpleNamespace(Response=Response))]
        for p in patches:
            p.start()
            self.addCleanup(p.stop)

    def call(self, action, body=b"", **kw):
        return backup.handle_backup(Request(action, body, **kw))

    def sync(self, media: dict[bytes, str], token="good-alice", **index_kw):
        """The client's full sync: begin → put_media for each missing → put_index."""
        index = index_for(media, **index_kw)
        r = self.call("begin", {"keep": {sha(d): len(d) for d in media}, "indexBytes": len(index)}, token=token)
        if r.status != 200:
            return r
        by_hash = {sha(d): d for d in media}
        for h in r.json()["missing"]:
            r = self.call("put_media", by_hash[h], token=token, hash=h)
            if r.status != 200:
                return r
        return self.call("put_index", index, token=token)

    # ── Protocol ────────────────────────────────────────────────────────────

    def test_round_trip(self):
        photo, audio = b"photo" * 100, b"audio" * 50
        self.assertEqual(self.call("status").json()["exists"], False)
        self.assertEqual(self.sync({photo: "jpg", audio: "m4a"}, word_sets=2, rule_sets=1).status, 200)

        status = self.call("status").json()
        self.assertTrue(status["exists"])
        self.assertEqual((status["wordSetCount"], status["ruleSetCount"]), (2, 1))
        self.assertEqual(status["limitBytes"], 100 * 1024 * 1024)
        index = self.call("get_index")
        self.assertEqual(status["usedBytes"], len(photo) + len(audio) + len(index.body))
        self.assertEqual(set(json.loads(index.body)["media"]), {sha(photo), sha(audio)})
        self.assertEqual(self.call("get_media", hash=sha(photo)).body, photo)

    def test_unchanged_media_is_not_requested_again(self):
        photo = b"photo"
        self.sync({photo: "jpg"})
        r = self.call("begin", {"keep": {sha(photo): len(photo)}, "indexBytes": 10})
        self.assertEqual(r.json()["missing"], [])

    def test_dropped_media_is_deleted(self):
        old, new = b"old photo", b"new photo"
        self.sync({old: "jpg"})
        self.sync({new: "jpg"})
        self.assertEqual(self.call("get_media", hash=sha(old)).status, 404)
        self.assertNotIn(sha(old), self.db.docs[("backups", "alice")].data["media"])
        self.assertEqual(self.call("get_media", hash=sha(new)).body, new)

    def test_users_are_isolated(self):
        photo = b"alice's photo"
        self.sync({photo: "jpg"})
        self.assertEqual(self.call("get_index", token="good-bob").status, 404)
        self.assertEqual(self.call("get_media", token="good-bob", hash=sha(photo)).status, 404)

    def test_delete_removes_everything(self):
        self.sync({b"p": "jpg"})
        self.assertEqual(self.call("delete").status, 200)
        self.assertFalse(self.call("status").json()["exists"])
        self.assertEqual(self.bucket.blobs, {})

    # ── Account deletion (account.py) ───────────────────────────────────────

    def delete_account(self, token="good-alice"):
        req = Request("", b"{}", token=token)
        return account.handle_delete_account(req)

    def test_delete_account_removes_the_user_and_all_their_data(self):
        self.sync({b"p": "jpg"})
        self.sync({b"q": "jpg"}, token="good-bob")
        self.db.collection("usage").document("alice").set({"x": 1})
        self.db.collection("reportCounts").document("alice").set({"x": 1})
        self.db.collection("reports").document("r1").set({"uid": "alice"})
        self.db.collection("reports").document("r2").set({"uid": "bob"})

        self.assertEqual(self.delete_account().status, 200)
        self.assertEqual(deleted_uids, {"alice"})
        self.assertFalse(any(n.startswith("backups/alice/") for n in self.bucket.blobs))
        self.assertIsNone(self.db.collection("backups").document("alice").data)
        self.assertIn(self.db.collection("usage").document("alice"), self.db.recursively_deleted)
        self.assertIn(self.db.collection("reportCounts").document("alice"), self.db.recursively_deleted)
        self.assertIsNone(self.db.collection("reports").document("r1").data)
        # Someone else's data is untouched.
        self.assertIsNotNone(self.db.collection("reports").document("r2").data)
        self.assertTrue(self.call("status", token="good-bob").json()["exists"])

    def test_delete_account_can_be_repeated(self):
        self.assertEqual(self.delete_account().status, 200)
        self.assertEqual(self.delete_account().status, 200)
        self.assertEqual(self.delete_account(token="forged").status, 401)

    def test_deleted_account_cannot_write_a_backup_again(self):
        self.delete_account()
        self.assertEqual(self.sync({b"p": "jpg"}).status, 401)
        self.assertEqual(self.bucket.blobs, {})

    # ── Validation ──────────────────────────────────────────────────────────

    def test_rejects_bad_auth_and_input(self):
        self.assertEqual(self.call("status", token=None).status, 401)
        self.assertEqual(self.call("status", token="forged").status, 401)
        self.assertEqual(self.call("nope").status, 400)
        self.assertEqual(self.call("put_media", b"data", hash=sha(b"other")).status, 400)
        self.assertEqual(self.call("put_media", b"data", hash="../../x").status, 400)
        self.assertEqual(self.call("get_media", hash="../index.json").status, 400)
        self.assertEqual(self.call("begin", {"keep": {"zz": 1}, "indexBytes": 1}).status, 400)
        self.assertEqual(self.call("put_index", b"not json").status, 400)

    def test_index_must_not_reference_unuploaded_media(self):
        r = self.call("put_index", index_for({b"never uploaded": "jpg"}))
        self.assertEqual((r.status, r.json()["code"]), (409, "missing_media"))

    def test_failed_upload_releases_its_reservation(self):
        self.bucket.fail_uploads = True
        r = self.call("put_media", b"photo", hash=sha(b"photo"))
        self.assertEqual(r.status, 502)
        self.assertEqual(self.db.docs[("backups", "alice")].data["media"], {})

    # ── 100 MB limit ────────────────────────────────────────────────────────

    def test_begin_refuses_a_snapshot_over_the_limit_without_pruning(self):
        photo = b"existing"
        self.sync({photo: "jpg"})
        big = {"a" * 64: backup.MAX_MEDIA_BYTES} | {c * 64: backup.MAX_MEDIA_BYTES for c in "bcd"}
        r = self.call("begin", {"keep": big, "indexBytes": 1000})
        self.assertEqual((r.status, r.json()["code"]), (413, "backup_full"))
        self.assertEqual(r.json()["projectedBytes"], 4 * backup.MAX_MEDIA_BYTES + 1000)
        # The existing backup is left intact.
        self.assertEqual(self.call("get_media", hash=sha(photo)).body, photo)

    def test_put_media_enforces_the_limit(self):
        with mock.patch.object(backup, "BACKUP_LIMIT_BYTES", 100):
            self.assertEqual(self.call("put_media", b"x" * 60, hash=sha(b"x" * 60)).status, 200)
            r = self.call("put_media", b"y" * 60, hash=sha(b"y" * 60))
            self.assertEqual((r.status, r.json()["code"]), (413, "backup_full"))
            # Re-sending a file already stored doesn't count twice.
            self.assertEqual(self.call("put_media", b"x" * 60, hash=sha(b"x" * 60)).status, 200)

    def test_space_freed_by_dropping_media_is_reusable(self):
        with mock.patch.object(backup, "BACKUP_LIMIT_BYTES", 1000):
            first = b"1" * 500
            self.assertEqual(self.sync({first: "jpg"}).status, 200)
            # Replacing it with another 500-byte file only fits because begin
            # drops the first one before the upload.
            self.assertEqual(self.sync({b"2" * 500: "jpg"}).status, 200)

    def test_put_index_counts_toward_the_limit(self):
        with mock.patch.object(backup, "BACKUP_LIMIT_BYTES", 50):
            r = self.call("put_index", index_for({}, word_sets=20))
            self.assertEqual((r.status, r.json()["code"]), (413, "backup_full"))

    def test_plan_begin_counts_stored_sizes_not_claimed_ones(self):
        missing, prune, projected = backup.plan_begin({"a": 900, "b": 50}, {"a": 1, "c": 30}, 20)
        self.assertEqual((missing, prune, projected), (["c"], ["b"], 900 + 30 + 20))


class QuotaTest(unittest.TestCase):
    """functions/quota.py: AI generation counters that survive deleting the
    account."""
    SECRET = "test-secret"
    NOW = datetime(2026, 12, 11, tzinfo=timezone.utc)

    @staticmethod
    def token(uid, google_id="g-123"):
        identities = {"google.com": [google_id]} if google_id else {}
        return {"uid": uid, "firebase": {"identities": identities}}

    def counter(self, db, decoded, bucket=quota.WORD_SETS, now=None):
        return quota.Counter(db, decoded, bucket, self.SECRET, now or self.NOW)

    def use(self, db, decoded, times=1, bucket=quota.WORD_SETS):
        c = self.counter(db, decoded, bucket)
        for _ in range(times):
            c.store(Tx(), c.count(Tx()) + 1, "ts")

    def test_count_survives_a_new_uid_for_the_same_google_account(self):
        db = DB()
        self.use(db, self.token("uid-before"), times=3)
        self.assertEqual(self.counter(db, self.token("uid-after")).count(), 3)

    def test_accounts_and_buckets_are_counted_separately(self):
        db = DB()
        self.use(db, self.token("a", "g-1"), times=2)
        self.assertEqual(self.counter(db, self.token("b", "g-2")).count(), 0)
        self.assertEqual(self.counter(db, self.token("a", "g-1"), quota.RULE_SETS).count(), 0)

    def test_new_month_starts_at_zero_and_counters_expire(self):
        db = DB()
        self.use(db, self.token("a"), times=2)
        doc = self.counter(db, self.token("a")).ref.data
        self.assertEqual(doc["expireAt"], datetime(2027, 1, 1, tzinfo=timezone.utc))
        self.assertEqual(set(doc), {"count", "updatedAt", "expireAt"})  # nothing identifying
        january = datetime(2027, 1, 2, tzinfo=timezone.utc)
        self.assertEqual(self.counter(db, self.token("a"), now=january).count(), 0)

    def test_key_is_a_keyed_hash_not_the_google_id(self):
        key = quota.account_key(self.token("a", "g-123"), self.SECRET)
        self.assertNotIn("g-123", key)
        self.assertNotEqual(key, quota.account_key(self.token("a", "g-123"), "other-secret"))
        # Without a provider identity it falls back to the uid.
        self.assertNotEqual(quota.account_key(self.token("a", None), self.SECRET),
                            quota.account_key(self.token("b", None), self.SECRET))

    def test_starts_from_the_old_per_uid_counter(self):
        db = DB()
        db.document("usage/a/months/2026-12").set({"count": 7})
        db.document("usage/a/ruleMonths/2026-12").set({"count": 2})
        self.assertEqual(self.counter(db, self.token("a")).count(), 7)
        self.assertEqual(self.counter(db, self.token("a"), quota.RULE_SETS).count(), 2)
        self.use(db, self.token("a"))
        self.assertEqual(self.counter(db, self.token("a")).count(), 8)
        # Deleting the account (and with it the old counter) changes nothing.
        db.document("usage/a/months/2026-12").delete()
        self.assertEqual(self.counter(db, self.token("new-uid")).count(), 8)


if __name__ == "__main__":
    unittest.main()
