"""Round-trip checks against an isolated, authenticated WebDAV share."""
import base64
import http.client
from pathlib import Path
import tempfile
import time
import threading
import unittest

from urllib.parse import urlencode
from network_server import management
from network_server.__main__ import NetworkDavServer, WebDavHandler, hash_password


class TransferTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve()
        self.server = NetworkDavServer(("127.0.0.1", 0), WebDavHandler)
        self.server.config = {
            "root": self.root, "quota_bytes": 5000000000, "anonymous": False, "writable": True,
            "users": {"test": hash_password("demo")}, "dummy_hash": hash_password("unused"),
        }
        self.addCleanup(self.server.server_close)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.shutdown)

    def request(self, method, path, body=b"", auth=True):
        client = http.client.HTTPConnection(*self.server.server_address, timeout=5)
        try:
            headers = {"Authorization": "Basic " + base64.b64encode(b"test:demo").decode()} if auth else {}
            client.request(method, path, body, headers)
            response = client.getresponse()
            return response.status, response.read()
        finally:
            client.close()

    def test_vault_manager(self):
        import json
        from xml.etree import ElementTree
        management.enable(self.server.config, "test")
        def call(password, method="PROPFIND", path="/", body=b"", extra=None):
            conn = http.client.HTTPConnection(*self.server.server_address, timeout=5)
            try:
                auth = base64.b64encode(("test:" + password).encode()).decode()
                conn.request(method, path, body, {"Authorization": "Basic " + auth, **(extra or {})})
                reply = conn.getresponse()
                return reply.status, reply.read()
            finally:
                conn.close()

        def unlock(key, secret):
            payload = json.dumps(["demo", key, secret, "until-lock"]).encode()
            code, data = call("mvp-unlock." + base64.b64encode(payload).decode())
            if code != 207:
                return code
            return ElementTree.fromstring(data).find(".//{urn:mega-vault}session").text

        (self.root / "old.txt").write_bytes(b"existing")
        self.assertIn(b"Protect existing share", call("demo", "GET", management.PANEL)[1])
        self.assertEqual(self.form(action="create", name="Family", password="one-password"), 303)
        self.assertEqual(self.form(action="create", name="Work", password="two-password"), 303)
        self.assertIn(b"Family", call("demo", "GET", management.PANEL)[1])
        status, listing = call("demo")
        self.assertEqual(status, 207)
        self.assertNotIn(b"old.txt", listing)
        names = json.loads(ElementTree.fromstring(listing).find(".//{urn:mega-vault}vaults").text)
        other = next(k for k in names if k != "library")
        self.assertEqual(call("demo", "GET", "/old.txt")[0], 403)
        self.assertEqual(call("demo", "PUT", "/bypass", b"no")[0], 403)
        self.assertEqual(unlock(other, "one-password"), 403)
        first = unlock("library", "one-password")
        second = unlock(other, "two-password")
        self.assertEqual(call(first, "GET", "/old.txt"), (200, b"existing"))
        self.assertEqual(call(second, "GET", "/old.txt")[0], 404)
        self.assertEqual(call(second, "PUT", "/old.txt", b"isolated")[0], 201)
        self.assertEqual(call(second, "GET", "/old.txt"), (200, b"isolated"))
        self.assertEqual(call(first, "GET", "/old.txt"), (200, b"existing"))
        self.assertEqual(call(first, "MVPLOCK")[0], 204)
        self.assertEqual(call(first, "GET", "/old.txt")[0], 401)
        self.assertEqual(call(second, "GET", "/old.txt"), (200, b"isolated"))
        self.assertEqual(call(second, "GET", management.PANEL)[0], 403)
        self.assertNotIn(b"old.txt", call("demo", "GET", management.PANEL)[1])
        conn = http.client.HTTPConnection(*self.server.server_address, timeout=5)
        conn.request("POST", management.PANEL, urlencode(dict(action="open", current="two-password",
                     id=other, csrf=self.server.config["csrf"])), {
                     "Authorization": "Basic " + base64.b64encode(b"test:demo").decode(),
                     "Content-Type": "application/x-www-form-urlencoded"})
        res = conn.getresponse()
        cookie = res.getheader("Set-Cookie").split(";")[0]
        res.read()
        conn.close()
        self.assertIn(b"old.txt", call("demo", "GET", management.PANEL, extra={"Cookie": cookie})[1])
        self.assertEqual(self.form(action="remove", id=other, current="two-password"), 303)
        self.assertEqual(call(second, "GET", "/old.txt")[0], 401)
        self.assertNotIn(b"old.txt", call("demo", "GET", management.PANEL, extra={"Cookie": cookie})[1])
        self.assertEqual(unlock(other, "two-password"), 403)
        self.assertEqual(self.form(action="restore-vault", id=other), 303)
        self.assertEqual(self.form(action="password", id=other, current="two-password", password="third-password"), 303)
        self.assertEqual(unlock(other, "two-password"), 403)
        self.assertEqual(call(unlock(other, "third-password"), "GET", "/old.txt"), (200, b"isolated"))

    def test_encrypted_objects(self):
        import json
        management.enable(self.server.config, "test")
        self.assertEqual(self.form(action="create", name="Sealed", mode="sealed"), 303)
        record = management.catalog(self.server.config)["library"]
        self.assertEqual(record, {"name":"Sealed", "sealed":True})
        password = "mvp-objects." + base64.b64encode(json.dumps(["demo", "library"]).encode()).decode()
        def request(method, path, body=b"", receipt=None):
            conn = http.client.HTTPConnection(*self.server.server_address, timeout=5)
            try:
                auth = base64.b64encode(("test:" + password).encode()).decode()
                conn.request(method, path, body, {"Authorization":"Basic " + auth})
                reply = conn.getresponse()
                if receipt is not None:
                    self.assertEqual(reply.getheader("Vault-SHA256"), receipt)
                return reply.status, reply.read()
            finally:
                conn.close()
        self.assertIn(b"native-v1", request("PROPFIND", "/")[1])
        self.assertEqual(request("PUT","/private.txt",b"never")[0],403)
        self.assertEqual(request("MKCOL","/folder")[0],403)
        import hashlib
        digest = hashlib.sha256(b"fixture").hexdigest()
        path = "/" + digest + ".vvp"
        self.assertEqual(request("PUT",path,b"corrupt")[0],422)
        self.assertEqual(request("GET",path)[0],404)
        self.assertEqual(request("PUT",path,b"fixture",digest)[0],201)
        self.assertEqual(request("PUT","/index.mvp", b"fixture",digest)[0],201)
        self.assertEqual(request("GET","/index.mvp"),(200,b"fixture"))
        self.assertEqual(self.request("GET","/index.mvp")[0],403)
        self.assertEqual(request("GET","/../.mvp-private/settings.json")[0],403)
        self.assertEqual(request("DELETE","/index.mvp")[0],403)
        self.assertNotIn(b"Open files", self.request("GET",management.PANEL)[1])

    def test_round_trip(self):
        data = bytes(range(256)) * 3000
        self.assertEqual(self.request("MKCOL", "/folder/")[0], 201)
        path = "/folder/a%20%23%25.bin"
        self.assertEqual(self.request("PUT", path, data)[0], 201)
        self.assertEqual(self.request("PUT", path, b"other")[0], 412)
        self.assertEqual(self.request("GET", path), (200, data))
        self.assertEqual(self.request("PUT", "/empty")[0], 201)
        self.assertEqual(self.request("GET", "/empty"), (200, b""))
        self.assertEqual(self.request("MKCOL", "/folder/")[0], 412)
        self.assertFalse(list(self.root.rglob(".mvp-part-*")))

    def test_partial_reads(self):
        (self.root / "video").write_bytes(b"0123456789")
        auth = "Basic " + base64.b64encode(b"test:demo").decode()
        def get(range_value, extra=None):
            client = http.client.HTTPConnection(*self.server.server_address, timeout=5)
            try:
                client.request("GET", "/video", headers={"Authorization": auth, "Range": range_value, **(extra or {})})
                response = client.getresponse()
                return response.status, response.getheader("Content-Range"), response.read()
            finally:
                client.close()
        self.assertEqual(get("bytes=2-5"), (206, "bytes 2-5/10", b"2345"))
        self.assertEqual(get("bytes=-3"), (206, "bytes 7-9/10", b"789"))
        self.assertEqual(get("bytes=8-"), (206, "bytes 8-9/10", b"89"))
        self.assertEqual(get("bytes=10-")[0], 416)
        self.assertEqual(get("bytes=1-2", {"If-Range": '"old"'})[2], b"0123456789")

    def test_quota_across_folders(self):
        self.server.config["quota_bytes"] = 5
        self.assertEqual(self.request("MKCOL", "/sub/")[0], 201)
        self.assertEqual(self.request("PUT", "/sub/file", b"123")[0], 201)
        self.assertEqual(self.request("PUT", "/too-big", b"456")[0], 507)
        self.assertFalse((self.root / "too-big").exists())
        self.assertEqual(self.request("PUT", "/fits", b"45")[0], 201)
        for folder in ("/", "/sub/"):
            status, xml = self.request("PROPFIND", folder)
            self.assertEqual(status, 207)
            self.assertIn(b"<D:quota-used-bytes>5<", xml)
            self.assertIn(b"<D:quota-available-bytes>0<", xml)

    def test_in_progress_copy_reserves_space_and_disconnect_releases_it(self):
        self.server.config["quota_bytes"] = 10
        client = http.client.HTTPConnection(*self.server.server_address, timeout=5)
        self.addCleanup(client.close)
        client.putrequest("PUT", "/partial")
        client.putheader("Authorization", "Basic " + base64.b64encode(b"test:demo").decode())
        client.putheader("Content-Length", "8")
        client.endheaders(b"12")
        for _ in range(150):
            if self.server.reserved_bytes == 8:
                break
            time.sleep(.02)
        self.assertEqual(self.server.reserved_bytes, 8)
        status, listing = self.request("PROPFIND", "/")
        self.assertEqual(status, 207)
        self.assertIn(b"<D:quota-available-bytes>2<", listing)
        self.assertIn(b"<D:quota-used-bytes>8<", listing)
        self.assertNotIn(b".mvp-part-", listing)
        self.assertEqual(self.request("PUT", "/other", b"123")[0], 507)
        client.close()
        for _ in range(150):
            if not self.server.reserved_bytes:
                break
            time.sleep(.02)
        self.assertEqual(self.server.reserved_bytes, 0)
        self.assertFalse(list(self.root.iterdir()))
        self.assertEqual(self.request("PUT", "/other", b"1234567890")[0], 201)

    def test_encrypted_creation_and_archive(self):
        management.enable(self.server.config, "test")
        self.assertIn(b"<M:empty", self.request("PROPFIND", "/")[1])
        page = self.request("GET", management.PANEL)[1]
        self.assertIn(b"Confirm password", page)
        self.assertNotIn(b'name="password"', page)
        self.assertEqual(self.form(action="create", mode="wrapped", name="Trips", keybox="invalid"), 409)
        box = "ab" * 76
        self.assertEqual(self.form(action="create", mode="wrapped", name="Trips", keybox=box), 303)
        self.assertEqual(management.catalog(self.server.config)["library"]["keybox"], box)
        page = self.request("GET", management.PANEL)[1]
        self.assertNotIn(box.encode(), page)
        self.assertIn(b"Archive Trips", page)
        self.assertNotIn(b"Keep encrypted files", page)
        self.assertEqual(self.form(action="remove", id="library", confirm="yes"), 303)
        self.assertIn(b"Restore vault", self.request("GET", management.PANEL)[1])
        self.assertEqual(self.form(action="restore-vault", id="library"), 303)
        self.assertEqual(management.catalog(self.server.config)["library"]["keybox"], box)

    def form(self, **fields):
        conn = http.client.HTTPConnection(*self.server.server_address, timeout=5)
        fields.setdefault("csrf", self.server.config["csrf"])
        try:
            conn.request("POST", management.PANEL, urlencode(fields), {
                "Authorization": "Basic " + base64.b64encode(b"test:demo").decode(),
                "Content-Type": "application/x-www-form-urlencoded"})
            response = conn.getresponse()
            response.read()
            return response.status
        finally:
            conn.close()

    def test_admin_trash_restore_and_purge(self):
        management.enable(self.server.config, "test")
        self.assertEqual(self.request("GET", management.PANEL, auth=False)[0], 401)
        self.assertEqual(self.request("MKCOL", "/folder/")[0], 201)
        self.assertEqual(self.request("PUT", "/folder/a%26b", b"sample")[0], 201)
        self.assertEqual(self.request("MVPTRASH", "/folder")[0], 204)
        self.assertEqual(self.request("GET", "/folder/a%26b")[0], 404)
        key = next((self.server.config["state"] / "trash").iterdir()).name
        self.assertEqual(self.request("GET", "/.mvp-private/settings.json")[0], 403)
        self.assertEqual(self.request("DELETE", "/")[0], 409)
        self.assertEqual(self.request("DELETE", "/%2E%2E/other")[0], 409)
        self.assertEqual(self.request("DELETE", "/.mvp-private")[0], 409)
        self.assertNotIn(b".mvp-private", self.request("PROPFIND", "/")[1])
        self.assertIn(b"trash-v1", self.request("PROPFIND", "/")[1])
        self.assertEqual(self.form(action="restore", id=key), 303)
        self.assertEqual(self.request("GET", "/folder/a%26b"), (200, b"sample"))
        self.assertEqual(self.form(action="trash", name="folder/a&b"), 303)
        key = next((self.server.config["state"] / "trash").iterdir()).name
        self.assertEqual(self.form(action="purge", id=key), 409)
        self.assertEqual(self.form(action="purge", id=key, confirm="yes"), 303)
        self.assertFalse(list((self.server.config["state"] / "trash").iterdir()))

    def test_settings_persist_and_require_owner(self):
        self.server.config["users"]["other"] = hash_password("other")
        management.enable(self.server.config, "other")
        self.assertEqual(self.request("GET", management.PANEL)[0], 403)
        self.assertEqual(self.request("DELETE", "/test")[0], 403)
        self.assertNotIn(b"trash-v1", self.request("PROPFIND", "/")[1])
        management.enable(self.server.config, "test")
        self.assertEqual(self.form(action="save", limit="4", csrf="wrong"), 403)
        self.assertEqual(self.form(action="save", limit="4"), 303)
        self.assertEqual(self.request("PUT", "/disabled")[0], 405)
        self.server.config.update(writable=True, quota_bytes=0)
        management.enable(self.server.config, "test")
        self.assertEqual(self.server.config["quota_bytes"], 4000000000)
        self.assertFalse(self.server.config["writable"])
        self.assertIn(b"4.00 GB", self.request("GET", management.PANEL)[1])
        self.assertEqual(self.form(action="save", limit="5", uploads="on"), 303)
        self.assertEqual(self.request("PUT", "/enabled", b"123")[0], 201)
        self.assertIn(b">4999999997<", self.request("PROPFIND", "/")[1])

    def test_conditional_document_save(self):
        self.server.config["quota_bytes"] = 5
        management.enable(self.server.config, "test")

        def send(method, data=None, headers=None):
            client = http.client.HTTPConnection(*self.server.server_address, timeout=5)
            try:
                auth = "Basic " + base64.b64encode(b"test:demo").decode()
                client.request(method, "/note.txt", data, {"Authorization": auth, **(headers or {})})
                reply = client.getresponse()
                return reply.status, reply.getheader("ETag"), reply.read()
            finally:
                client.close()

        status, first, _ = send("PUT", b"first", {"If-None-Match": "*"})
        self.assertEqual(status, 201)
        self.assertTrue(first)
        self.assertEqual(send("GET"), (200, first, b"first"))
        self.assertEqual(send("PUT", b"second", {"If-Match": first})[0], 507)
        status, second, _ = send("PUT", b"next", {"If-Match": first})
        self.assertEqual(status, 200)
        self.assertNotEqual(first, second)
        self.assertEqual(send("PUT", b"stale", {"If-Match": first})[0], 412)
        self.assertEqual(send("GET"), (200, second, b"next"))
        self.assertEqual(send("PUT", b"third", {"If-Match": second})[0], 200)

    def test_access_and_paths(self):
        for method in ("MKCOL", "PUT"):
            self.assertEqual(self.request(method, "/item", auth=False)[0], 401)
            self.assertEqual(self.request(method, "/%2E%2E/item")[0], 403)
            self.assertEqual(self.request(method, "/missing/item")[0], 409)
        self.server.config["writable"] = False
        for method in ("MKCOL", "PUT"):
            self.assertEqual(self.request(method, "/item")[0], 405)
        self.assertFalse(list(self.root.iterdir()))
