"""Round-trip checks against an isolated, authenticated WebDAV share."""
import base64
import http.client
from pathlib import Path
import tempfile
import threading
import unittest

from network_server.__main__ import NetworkDavServer, WebDavHandler, hash_password


class TransferTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve()
        self.server = NetworkDavServer(("127.0.0.1", 0), WebDavHandler)
        self.server.config = {
            "root": self.root, "anonymous": False, "writable": True,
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

    def test_access_and_paths(self):
        for method in ("MKCOL", "PUT"):
            self.assertEqual(self.request(method, "/item", auth=False)[0], 401)
            self.assertEqual(self.request(method, "/%2E%2E/item")[0], 403)
            self.assertEqual(self.request(method, "/missing/item")[0], 409)
        self.server.config["writable"] = False
        for method in ("MKCOL", "PUT"):
            self.assertEqual(self.request(method, "/item")[0], 405)
        self.assertFalse(list(self.root.iterdir()))
