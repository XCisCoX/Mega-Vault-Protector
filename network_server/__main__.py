#!/usr/bin/env python3
"""Mega Vault Protect network-directory WebDAV server.

WebDAV with optional authenticated uploads over TLS. Standard
library only (Python 3.12+), intended to run as a standalone executable/systemd
service on an Ubuntu server. Clients can also connect to any standard WebDAV
server (Nextcloud, nginx, Apache); this executable is for self-hosting a folder.

Usage:
  python3 -m network_server hash-password alice
  python3 -m network_server serve --root /srv/share --users-file users.txt \
      --cert /etc/mvp-net/cert.pem --key /etc/mvp-net/key.pem
"""
from __future__ import annotations

import argparse
import base64
import getpass
import json
import hashlib
import hmac
import mimetypes
import re
import os
import secrets
import shutil
import ssl
import subprocess
import sys
import time
import tempfile
import threading
from email.utils import formatdate
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import quote, unquote, urlsplit
from xml.sax.saxutils import escape

if __package__:
    from . import management
else:
    import management  # zipapp or direct script

PROTOCOL_NAME = "mvp-network-v1"
SCRYPT_N = 2**14
SCRYPT_R = 8
SCRYPT_P = 1
SCRYPT_MAXMEM = 64 * 1024 * 1024
CHUNK = 256 * 1024

ALLOWED_METHODS = "OPTIONS, GET, HEAD, PROPFIND"
FFMPEG_PATH = shutil.which("ffmpeg")


def hash_password(password: str, salt: bytes | None = None) -> str:
    salt = salt if salt is not None else secrets.token_bytes(16)
    digest = hashlib.scrypt(
        password.encode("utf-8"),
        salt=salt,
        n=SCRYPT_N,
        r=SCRYPT_R,
        p=SCRYPT_P,
        maxmem=SCRYPT_MAXMEM,
        dklen=32,
    )
    return "scrypt${}${}${}${}${}".format(
        SCRYPT_N,
        SCRYPT_R,
        SCRYPT_P,
        base64.b64encode(salt).decode("ascii"),
        base64.b64encode(digest).decode("ascii"),
    )


def verify_password(password: str, stored: str) -> bool:
    try:
        scheme, n, r, p, salt_b64, digest_b64 = stored.split("$", 5)
        if scheme != "scrypt":
            return False
        salt = base64.b64decode(salt_b64)
        expected = base64.b64decode(digest_b64)
        actual = hashlib.scrypt(
            password.encode("utf-8"),
            salt=salt,
            n=int(n),
            r=int(r),
            p=int(p),
            maxmem=SCRYPT_MAXMEM,
            dklen=len(expected),
        )
        return hmac.compare_digest(actual, expected)
    except (ValueError, TypeError):
        return False


def load_users(path: str | None) -> dict[str, str]:
    users: dict[str, str] = {}
    if not path:
        return users
    with open(path, "r", encoding="utf-8") as handle:
        for line_number, raw in enumerate(handle, 1):
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            if ":" not in line:
                raise SystemExit(f"{path}:{line_number}: expected user:hash")
            user, stored = line.split(":", 1)
            user = user.strip()
            if not user or not stored.startswith("scrypt$"):
                raise SystemExit(f"{path}:{line_number}: invalid user entry")
            users[user] = stored.strip()
    return users


def add_plain_users(users: dict[str, str], specs: list[str]) -> None:
    for spec in specs:
        if ":" not in spec:
            raise SystemExit("--user expects USER:PASSWORD")
        user, password = spec.split(":", 1)
        if not user:
            raise SystemExit("--user expects a non-empty user name")
        users[user] = hash_password(password)


def is_loopback(bind: str) -> bool:
    return bind in {"127.0.0.1", "::1", "localhost"}


def safe_resolve(root: Path, url_path: str) -> tuple[Path, str] | None:
    """Map a URL path to a path inside root. Returns (path, canonical_url_path)."""
    decoded = unquote(urlsplit(url_path).path)
    if "\\" in decoded or any(management.hidden(part) for part in decoded.split("/")):
        return None
    if "\x00" in decoded:
        return None
    parts = [part for part in decoded.split("/") if part not in ("", ".")]
    if any(part == ".." for part in parts):
        return None
    candidate = root
    for part in parts:
        candidate = candidate / part
    try:
        resolved = candidate.resolve(strict=False)
    except OSError:
        return None
    try:
        if any(management.hidden(p) for p in resolved.relative_to(root).parts):
            return None
    except ValueError:
        return None
    canonical_parts = [quote(part, safe="") for part in parts]
    canonical = "/" + "/".join(canonical_parts)
    if decoded.endswith("/") and not canonical.endswith("/"):
        canonical += "/"
    return resolved, canonical


def file_version(stat):
    # Every remote write publishes a new inode. Include local edits too.
    return f'"{stat.st_ino:x}-{stat.st_mtime_ns:x}-{stat.st_size:x}"'


class WebDavHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "mvp-network-server"
    sys_version = ""

    def handle(self) -> None:
        # Windows clients can close a keep-alive socket between requests.
        # The transfer's finally blocks still run on an interrupted upload.
        try:
            super().handle()
        except (ConnectionResetError, ConnectionAbortedError, BrokenPipeError, ssl.SSLEOFError):
            self.close_connection = True

    def log_message(self, fmt: str, *args) -> None:
        sys.stderr.write("%s - %s\n" % (self.address_string(), fmt % args))

    # -- helpers ---------------------------------------------------------
    @property
    def config(self):
        return getattr(self, "_scope", self.server.config)

    def handle_one_request(self):
        self.empty_store = False
        self.vault_key = self.catalogue = self.unlock_token = None
        self.sealed = False
        self._scope = self.server.config
        super().handle_one_request()

    @staticmethod
    def hash_vault(password):
        if not 8 <= len(password) <= 512:
            raise ValueError("Use 8 to 512 characters for the vault password.")
        return hash_password(password)

    check_vault = staticmethod(verify_password)

    def select_vault(self, user, password):
        cfg = self.server.config
        if not cfg.get("admin"):
            return False
        with self.server.quota_lock:
            records = management.catalog(cfg)
            if not records:
                return False
            if password.startswith("mvp-session."):
                session = self.server.sessions.get(password)
                if (session and session[0] == user and (session[2] is None or session[2] > time.monotonic())
                        and not records.get(session[1], {}).get("sealed")):
                    self.user = user
                    self.vault_token = password
                    self.vault_key = session[1]
                    self._scope = management.scope(cfg, self.vault_key)
                    return True
        return False

    def send_plain(self, status: int, message: str, extra_headers: dict[str, str] | None = None) -> None:
        # A rejected request can still have an unread body on the socket.
        if status >= 400:
            self.close_connection = True
        body = (message + "\n").encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "text/plain; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Cache-Control", "no-store")
        if self.close_connection and "Connection" not in (extra_headers or {}):
            self.send_header("Connection", "close")
        if extra_headers:
            for key, value in extra_headers.items():
                self.send_header(key, value)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def authorized(self) -> bool:
        if self.config["anonymous"]:
            return True
        header = self.headers.get("Authorization", "")
        if not header.startswith("Basic "):
            self.send_plain(
                HTTPStatus.UNAUTHORIZED,
                "Authentication required.",
                {"WWW-Authenticate": 'Basic realm="Mega Vault Network"'},
            )
            return False
        try:
            decoded = base64.b64decode(header[6:].strip(), validate=True).decode("utf-8")
        except (ValueError, UnicodeDecodeError):
            self.send_plain(HTTPStatus.UNAUTHORIZED, "Authentication required.",
                            {"WWW-Authenticate": 'Basic realm="Mega Vault Network"'})
            return False
        if ":" not in decoded:
            self.send_plain(HTTPStatus.UNAUTHORIZED, "Authentication required.",
                            {"WWW-Authenticate": 'Basic realm="Mega Vault Network"'})
            return False
        user, password = decoded.split(":", 1)
        if self.select_vault(user, password):
            return True
        # Only the account credential and opaque vault id travel over the
        # wire. The local vault secret never participates in HTTP authentication.
        objects = None
        if password.startswith("mvp-objects."):
            try:
                pair = json.loads(base64.b64decode(password[12:], validate=True))
                if not isinstance(pair, list) or len(pair) != 2 or not all(isinstance(s, str) for s in pair):
                    raise ValueError()
                password, objects = pair
            except (ValueError, TypeError):
                self.send_plain(400, "Invalid object request.")
                return False
        unlock = None
        if objects is None and password.startswith("mvp-unlock.") and self.command == "PROPFIND":
            try:
                unlock = json.loads(base64.b64decode(password[11:], validate=True))
                if not isinstance(unlock, list) or len(unlock) not in (3, 4) or not all(isinstance(v, str) for v in unlock):
                    raise ValueError()
                password, key, secret = unlock[:3]
            except (ValueError, TypeError):
                self.send_plain(400, "Invalid unlock request.")
                return False
        stored = self.config["users"].get(user)
        # Always run one scrypt verification to avoid a user-enumeration timing gap.
        reference = stored if stored is not None else self.config["dummy_hash"]
        matched = verify_password(password, reference)
        if stored is None or not matched:
            self.send_plain(HTTPStatus.UNAUTHORIZED, "The user name or password is wrong.",
                            {"WWW-Authenticate": 'Basic realm="Mega Vault Network"'})
            return False
        self.user = user
        if not self.config.get("admin"):
            if objects is not None:
                self.send_plain(403, "Managed storage required.")
                return False
            return True
        if objects is not None:
            with self.server.quota_lock:
                entry = management.catalog(self.config).get(objects)
                if not entry or entry.get("removed") or not entry.get("sealed"):
                    self.send_plain(403, "Encrypted storage unavailable.")
                    return False
                self.vault_key = objects
                self.sealed = True
                self.keybox = entry.get("keybox", "")
                self._scope = management.scope(self.config, objects)
            path = urlsplit(self.path).path
            if (self.command == "PROPFIND" and path == "/") or (
                    self.command in {"GET", "HEAD", "PUT"} and
                    re.fullmatch(r"/(?:index\.mvp|[a-f0-9]{64}\.vvp)", path)):
                return True
            self.send_plain(403, "Encrypted objects only.")
            return False
        if urlsplit(self.path).path == management.PANEL and self.command in ("GET", "POST", "MVPCREATE"):
            return True
        with self.server.quota_lock:
            records = management.catalog(self.config)
        if (not records and self.command == "PROPFIND" and self.user == self.config["admin"]
                and objects is None and unlock is None and self.config["writable"]
                and not any(not management.hidden(item.name) for item in self.config["root"].iterdir())):
            self.empty_store = True
            self.catalogue = {}
            return True
        if not records:
            if unlock is not None or objects is not None:
                self.send_plain(409, "Vault management is not configured.")
                return False
            return True
        if unlock is None:
            if self.command == "PROPFIND":
                self.catalogue = {k: v["name"] for k, v in records.items() if not v.get("removed")}
                return True
            self.send_plain(403, "Unlock a vault first.")
            return False
        record = records.get(key)
        if not record or record.get("removed") or record.get("sealed") or not verify_password(secret, record["hash"]):
            self.send_plain(403, "Incorrect vault password.")
            return False
        with self.server.quota_lock:
            if management.catalog(self.config).get(key) != record:
                self.send_plain(409, "Vault changed. Open it again.")
                return False
            self.vault_key = key
            self._scope = management.scope(self.config, key)
            self.unlock_token = "mvp-session." + secrets.token_urlsafe(32)
            sessions = self.server.sessions
            if len(sessions) >= 2048:
                sessions.pop(next(iter(sessions)))
            until_lock = unlock[3:] == ["until-lock"]
            sessions[self.unlock_token] = (user, key, None if until_lock else time.monotonic() + 43200)
        return True

    def target(self) -> tuple[Path, str] | None:
        result = safe_resolve(self.config["root"], self.path)
        if result is None:
            self.send_plain(HTTPStatus.FORBIDDEN, "Forbidden path.")
            return None
        return result

    def used_bytes(self, directory=None) -> int:
        def fail(error):
            raise error

        if directory is None and self.server.config.get("admin"):
            cfg = self.server.config
            return self.used_bytes(cfg["root"]) + sum(
                self.used_bytes(management.scope(cfg, key)["root"])
                for key in management.catalog(cfg) if key != "library")
        total = 0
        for parent, dirs, names in os.walk(directory or self.config["root"], onerror=fail):
            dirs[:] = [d for d in dirs if not management.hidden(d)]
            for name in names:
                if management.hidden(name):
                    continue
                path = Path(parent) / name
                if not path.is_symlink():
                    total += path.stat().st_size
        return total

    def prop_entry(self, path: Path, href: str, display_name: str, quota=None) -> str:
        is_dir = path.is_dir()
        try:
            stat = path.stat()
            modified = formatdate(stat.st_mtime, usegmt=True)
            length = stat.st_size
        except OSError:
            modified = formatdate(time.time(), usegmt=True)
            length = 0
        resource_type = "<D:collection/>" if is_dir else ""
        props = [
            f"<D:displayname>{escape(display_name)}</D:displayname>",
            f"<D:resourcetype>{resource_type}</D:resourcetype>",
            f"<D:getlastmodified>{escape(modified)}</D:getlastmodified>",
        ]
        try:
            props.append(f"<D:getetag>{escape(file_version(path.stat()))}</D:getetag>")
        except OSError:
            pass
        if self.config.get("admin") and self.user == self.config["admin"]:
            props.append('<M:manage xmlns:M="urn:mega-vault">trash-v1</M:manage>')
        if self.sealed and path == self.config["root"]:
            props.append('<M:objects xmlns:M="urn:mega-vault">native-v1</M:objects>')
            if self.keybox:
                props.append(f'<M:keybox xmlns:M="urn:mega-vault">{escape(self.keybox)}</M:keybox>')
        if self.unlock_token and path == self.config["root"]:
            props.append(f'<M:session xmlns:M="urn:mega-vault">{self.unlock_token}</M:session>')
        if FFMPEG_PATH and not self.sealed:
            props.append('<M:thumbs xmlns:M="urn:mega-vault">ffmpeg</M:thumbs>')
        if quota is not None:
            used, limit = quota
            props.extend([
                f"<D:quota-used-bytes>{used}</D:quota-used-bytes>",
                f"<D:quota-available-bytes>{max(0, limit - used)}</D:quota-available-bytes>",
            ])
        if not is_dir:
            props.append(f"<D:getcontentlength>{length}</D:getcontentlength>")
            content_type = mimetypes.guess_type(path.name)[0] or "application/octet-stream"
            props.append(f"<D:getcontenttype>{escape(content_type)}</D:getcontenttype>")
        return (
            "<D:response>"
            f"<D:href>{escape(href)}</D:href>"
            "<D:propstat><D:prop>" + "".join(props) + "</D:prop>"
            "<D:status>HTTP/1.1 200 OK</D:status></D:propstat>"
            "</D:response>"
        )

    # -- methods ---------------------------------------------------------
    def allowed_methods(self) -> str:
        methods = ALLOWED_METHODS + (", PUT, MKCOL" if self.config.get("writable") else "")
        if self.config.get("admin"):
            methods += ", DELETE, MVPCREATE"
            if self.config.get("writable"):
                methods += ", MOVE"
        return methods

    def do_OPTIONS(self) -> None:
        self.send_response(HTTPStatus.OK)
        self.send_header("DAV", "1")
        self.send_header("Allow", self.allowed_methods())
        self.send_header("MS-Author-Via", "DAV")
        self.send_header("Content-Length", "0")
        self.end_headers()

    def do_PROPFIND(self) -> None:
        if not self.authorized():
            return
        if self.catalogue is not None:
            self.close_connection = True
            admin = '<M:manage>trash-v1</M:manage>' if self.user == self.config["admin"] else ""
            if getattr(self, "empty_store", False):
                admin += '<M:empty xmlns:M="urn:mega-vault">true</M:empty>'
            data = escape(json.dumps(self.catalogue))
            sealed = escape(json.dumps([k for k, v in management.catalog(self.config).items()
                                        if v.get("sealed") and k in self.catalogue]))
            body = ('<D:multistatus xmlns:D="DAV:" xmlns:M="urn:mega-vault"><D:response>'
                    '<D:href>/</D:href><D:propstat><D:prop><D:resourcetype><D:collection/></D:resourcetype>'
                    f'{admin}<M:vaults>{data}</M:vaults><M:sealed>{sealed}</M:sealed></D:prop><D:status>HTTP/1.1 200 OK</D:status>'
                    '</D:propstat></D:response></D:multistatus>').encode()
            self.send_response(207)
            self.send_header("Content-Type", "application/xml; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(body)
            return
        target = self.target()
        if target is None:
            return
        path, href = target
        if not path.exists():
            self.send_plain(HTTPStatus.NOT_FOUND, "That folder can't be found on the server.")
            return
        depth = (self.headers.get("Depth") or "1").strip().lower()
        if depth not in {"0", "1"}:
            self.send_plain(HTTPStatus.FORBIDDEN, "Only Depth: 0 and Depth: 1 are supported.")
            return
        # Always consume a complete request before reusing a connection.
        lengths = self.headers.get_all("Content-Length", ["0"])
        if ("Transfer-Encoding" in self.headers or len(lengths) != 1
                or not lengths[0].isascii() or not lengths[0].isdigit() or len(lengths[0]) > 19):
            self.send_plain(400, "Invalid listing request length.")
            return
        remaining = int(lengths[0])
        if remaining > 1024 * 1024:
            self.send_plain(413, "Listing request too large.")
            return
        while remaining:
            chunk = self.rfile.read(min(64 * 1024, remaining))
            if not chunk:
                self.send_plain(400, "Incomplete listing request.")
                return
            remaining -= len(chunk)

        entries: list[str] = []
        display = path.name if path != self.config["root"] else self.config["root"].name or "root"
        dir_href = href if path.is_dir() else href
        if path.is_dir() and not dir_href.endswith("/"):
            dir_href += "/"
        quota = None
        if self.config.get("quota_bytes"):
            try:
                # Use the same snapshot as PUT. Publication exchanges reserved
                # bytes for a completed file while holding this lock.
                with self.server.quota_lock:
                    quota = self.used_bytes() + self.server.reserved_bytes, self.config["quota_bytes"]
            except OSError:
                self.send_plain(500, "Could not read storage usage.")
                return
        entries.append(self.prop_entry(path, dir_href, display, quota))
        if path.is_dir() and depth == "1":
            try:
                children = sorted(
                    (child for child in path.iterdir() if not management.hidden(child.name)),
                    key=lambda child: (not child.is_dir(), child.name.casefold()),
                )
            except OSError:
                self.send_plain(HTTPStatus.INTERNAL_SERVER_ERROR, "Could not read that folder.")
                return
            for child in children:
                if child.is_symlink():
                    try:
                        child.resolve(strict=True).relative_to(self.config["root"])
                    except (OSError, ValueError):
                        continue
                child_href = dir_href + quote(child.name, safe="")
                if child.is_dir():
                    child_href += "/"
                entries.append(self.prop_entry(child, child_href, child.name))
        body = (
            '<?xml version="1.0" encoding="utf-8"?>'
            '<D:multistatus xmlns:D="DAV:">' + "".join(entries) + "</D:multistatus>"
        ).encode("utf-8")
        self.send_response(HTTPStatus.MULTI_STATUS)
        self.send_header("Content-Type", "application/xml; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("DAV", "1")
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def serve_file(self, head_only: bool) -> None:
        if not self.authorized():
            return
        target = self.target()
        if target is None:
            return
        path, _ = target
        if not path.exists():
            self.send_plain(HTTPStatus.NOT_FOUND, "That file can't be found on the server.")
            return
        if path.is_dir():
            self.send_plain(HTTPStatus.METHOD_NOT_ALLOWED, "This is a folder; use PROPFIND.",
                            {"Allow": self.allowed_methods()})
            return
        thumbnail = self.headers.get("X-MVP-Thumbnail") if not head_only else None
        if self.sealed and thumbnail is not None:
            self.send_plain(403, "Thumbnails are generated on the client.")
            return
        if thumbnail is not None:
            if not FFMPEG_PATH:
                self.send_plain(HTTPStatus.NOT_IMPLEMENTED, "Thumbnails are unavailable on this server.")
                return
            try:
                max_dim = max(32, min(1024, int(thumbnail.strip())))
            except ValueError:
                self.send_plain(HTTPStatus.BAD_REQUEST, "Invalid thumbnail size.")
                return
            try:
                stat = path.stat()
                produced = subprocess.run(
                    [FFMPEG_PATH, "-v", "error", "-nostdin", "-threads", "1", "-i", str(path),
                     "-map", "0:v:0", "-frames:v", "1",
                     "-vf", f"scale={max_dim}:{max_dim}:force_original_aspect_ratio=decrease",
                     "-f", "image2pipe", "-vcodec", "mjpeg", "pipe:1"],
                    stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=12, check=False)
            except (OSError, subprocess.SubprocessError):
                self.send_plain(HTTPStatus.NOT_FOUND, "No thumbnail for this file.")
                return
            image = produced.stdout
            if produced.returncode != 0 or not image.startswith(b"\xff\xd8"):
                self.send_plain(HTTPStatus.NOT_FOUND, "No thumbnail for this file.")
                return
            self.send_response(HTTPStatus.OK)
            self.send_header("Content-Type", "image/jpeg")
            self.send_header("Content-Length", str(len(image)))
            self.send_header("ETag", file_version(stat))
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("Cache-Control", "private, max-age=60")
            self.end_headers()
            try:
                self.wfile.write(image)
            except (BrokenPipeError, ConnectionResetError):
                return
            return
        try:
            handle = path.open("rb")
            stat = os.fstat(handle.fileno())
        except OSError:
            self.send_plain(HTTPStatus.FORBIDDEN, "That file cannot be read.")
            return
        with handle:
            content_type = mimetypes.guess_type(path.name)[0] or "application/octet-stream"
            start, end = 0, stat.st_size - 1
            ranged = False
            range_header = self.headers.get("Range") if not head_only else None
            if range_header and (not self.headers.get("If-Range") or
                                 self.headers.get("If-Range") == file_version(stat)):
                try:
                    unit, value = range_header.split("=", 1)
                    first, last = value.split("-", 1)
                    if unit != "bytes" or "," in value or not stat.st_size:
                        raise ValueError()
                    if first:
                        if not first.isascii() or not first.isdecimal():
                            raise ValueError()
                        start = int(first)
                        if last:
                            if not last.isascii() or not last.isdecimal():
                                raise ValueError()
                            end = min(int(last), end)
                    else:
                        if not last.isascii() or not last.isdecimal() or int(last) == 0:
                            raise ValueError()
                        start = max(0, stat.st_size - int(last))
                    if start >= stat.st_size or end < start:
                        raise ValueError()
                    ranged = True
                except ValueError:
                    self.send_plain(HTTPStatus.REQUESTED_RANGE_NOT_SATISFIABLE,
                                    "Invalid byte range.", {"Content-Range": f"bytes */{stat.st_size}"})
                    return
            self.send_response(HTTPStatus.PARTIAL_CONTENT if ranged else HTTPStatus.OK)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Disposition", "attachment")
            self.send_header("Content-Security-Policy", "sandbox; default-src 'none'")
            self.send_header("Content-Length", str(end - start + 1))
            if ranged:
                self.send_header("Content-Range", f"bytes {start}-{end}/{stat.st_size}")
            self.send_header("ETag", file_version(stat))
            self.send_header("Last-Modified", formatdate(stat.st_mtime, usegmt=True))
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            if head_only:
                return
            try:
                handle.seek(start)
                remaining = end - start + 1
                while remaining:
                    chunk = handle.read(min(CHUNK, remaining))
                    if not chunk:
                        break
                    self.wfile.write(chunk)
                    remaining -= len(chunk)
            except (BrokenPipeError, ConnectionResetError):
                return

    def do_GET(self) -> None:
        if self.config.get("admin") and urlsplit(self.path).path == "/":
            self.send_response(303)
            self.send_header("Location", management.PANEL)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if self.config.get("admin") and urlsplit(self.path).path == management.PANEL:
            management.dispatch(self)
            return
        self.serve_file(False)

    def do_HEAD(self) -> None:
        self.serve_file(True)

    def not_allowed(self) -> None:
        if not self.authorized():
            return
        self.send_plain(HTTPStatus.METHOD_NOT_ALLOWED,
                        "Supported methods: " + self.allowed_methods(),
                        {"Allow": self.allowed_methods()})

    def create_resource(self, directory: bool) -> None:
        # Early rejections may leave a body unread. Never reuse that connection.
        self.close_connection = True
        if not self.config.get("writable") or self.config["anonymous"]:
            self.not_allowed()
            return
        if not self.authorized():
            return
        target = self.target()
        if target is None:
            return
        path, _ = target
        raw = unquote(urlsplit(self.path).path, errors="replace")
        if (path == self.config["root"] or "\\" in raw or ":" in raw
                or "\ufffd" in raw or any(ord(c) < 32 for c in raw)
                or (not directory and raw.endswith("/"))):
            self.send_plain(403, "Invalid destination.")
            return
        lengths = self.headers.get_all("Content-Length", [])
        if not lengths and directory:
            lengths = ["0"]
        if ("Transfer-Encoding" in self.headers or len(lengths) != 1
                or not lengths[0].isascii() or not lengths[0].isdigit() or len(lengths[0]) > 19):
            self.send_plain(411, "A single Content-Length is required.")
            return
        remaining = int(lengths[0])
        if directory and remaining:
            self.send_plain(415, "MKCOL must have an empty body.")
            return
        expected = self.headers.get("If-Match")
        if expected is not None:
            if (directory or not self.config.get("admin") or (not self.sealed and self.user != self.config["admin"])
                    or "If-None-Match" in self.headers):
                self.send_plain(403, "Editing requires the share owner.")
                return
        elif path.exists():
            self.send_plain(412, "Destination already exists.")
            return
        reserved = 0
        response = {"Connection": "close"}
        active = False
        try:
            with self.server.quota_lock:
                if not self.config["writable"]:
                    self.send_plain(403, "Uploads disabled.")
                    return
                if directory:
                    path.mkdir()
                else:
                    old_size = 0
                    if expected is not None:
                        if not path.is_file() or file_version(path.stat()) != expected:
                            self.send_plain(412, "The file has changed. Reopen it before saving.")
                            return
                        old_size = path.stat().st_size
                    growth = max(0, remaining - old_size)
                    limit = self.config.get("quota_bytes")
                    if limit and self.used_bytes() + self.server.reserved_bytes + growth > limit:
                        self.send_plain(507, "Share storage limit exceeded.")
                        return
                    reserved = growth
                    self.server.reserved_bytes += reserved
                    self.server.active_uploads += 1
                    active = True
            if not directory:
                # A hard link publishes only a complete file and never replaces
                # a competing upload. Stage on the destination filesystem.
                with tempfile.NamedTemporaryFile(dir=path.parent, prefix=".mvp-part-",
                                                 delete=False) as tmp:
                    staged = Path(tmp.name)
                    try:
                        self.connection.settimeout(60)
                        digest = hashlib.sha256() if self.sealed else None
                        while remaining:
                            block = self.rfile.read(min(CHUNK, remaining))
                            if not block:
                                self.send_plain(400, "Incomplete upload.")
                                return
                            tmp.write(block)
                            if digest is not None:
                                digest.update(block)
                            remaining -= len(block)
                        tmp.close()
                        if digest is not None:
                            checksum = digest.hexdigest()
                            if path.suffix == ".vvp" and path.stem != checksum:
                                self.send_plain(422, "Encrypted package checksum mismatch.")
                                return
                            response["Vault-SHA256"] = checksum
                        with self.server.quota_lock:
                            if expected is not None:
                                if not path.is_file() or file_version(path.stat()) != expected:
                                    self.send_plain(412, "Another edit was saved first.")
                                    return
                                os.replace(staged, path)
                            else:
                                os.link(staged, path)
                                staged.unlink()
                            response["ETag"] = file_version(path.stat())
                            self.server.reserved_bytes -= reserved
                            reserved = 0
                    finally:
                        tmp.close()
                        staged.unlink(missing_ok=True)
        except FileExistsError:
            self.send_plain(412, "Destination already exists.")
            return
        except (FileNotFoundError, NotADirectoryError):
            self.send_plain(409, "Parent folder does not exist.")
            return
        except PermissionError:
            self.send_plain(403, "Write access denied.")
            return
        except TimeoutError:
            self.send_plain(408, "Upload timed out.")
            return
        except (ConnectionError, ssl.SSLEOFError):
            return
        except OSError:
            self.send_plain(507, "Could not store the upload.")
            return
        finally:
            if active:
                with self.server.quota_lock:
                    self.server.reserved_bytes -= reserved
                    self.server.active_uploads -= 1
        self.send_plain(200 if expected is not None else 201, "Saved.", response)

    def do_PUT(self) -> None:
        self.create_resource(False)

    # Dedicated verb lets the desktop request recoverable deletion without
    # sending a permanent DELETE to an unrelated DAV implementation.
    def do_MVPLOCK(self):
        self.close_connection = True
        if not self.authorized():
            return
        if not self.vault_key:
            self.send_plain(403, "No vault session.")
            return
        with self.server.quota_lock:
            self.server.sessions.pop(self.vault_token, None)
        self.send_response(204)
        self.send_header("Connection", "close")
        self.end_headers()

    def do_MVPTRASH(self) -> None:
        self.do_DELETE()

    def do_DELETE(self) -> None:
        self.close_connection = True
        if not self.config.get("admin"):
            self.not_allowed()
            return
        if not self.authorized():
            return
        if self.user != self.config["admin"]:
            self.send_plain(403, "Administrator access required.")
            return
        try:
            raw = unquote(urlsplit(self.path).path, errors="strict").strip("/")
            with self.server.quota_lock:
                if self.server.active_uploads:
                    raise ValueError("An upload is in progress.")
                management.move_to_trash(self.config, raw)
        except (OSError, ValueError):
            self.send_plain(409, "Cannot trash this path. Refresh and retry after any uploads finish.")
            return
        self.send_response(204)
        self.send_header("Connection", "close")
        self.end_headers()

    def do_MKCOL(self) -> None:
        self.create_resource(True)

    def do_MOVE(self) -> None:
        self.close_connection = True
        if not (self.config.get("admin") and self.config.get("writable")):
            self.not_allowed()
            return
        if not self.authorized():
            return
        if self.user != self.config["admin"]:
            self.send_plain(403, "Administrator access required.")
            return
        destination = self.headers.get("Destination")
        if not destination:
            self.send_plain(400, "Moving requires a Destination header.")
            return
        source_target = self.target()
        if source_target is None:
            return
        source, _ = source_target
        if source == self.config["root"]:
            self.send_plain(403, "Cannot move the share root.")
            return
        try:
            destination_target = safe_resolve(self.config["root"], urlsplit(destination).path)
        except (ValueError, UnicodeDecodeError):
            destination_target = None
        if destination_target is None:
            self.send_plain(403, "Invalid destination.")
            return
        target, _ = destination_target
        if target == self.config["root"] or target == source:
            self.send_plain(412, "Destination already exists.")
            return
        if target.exists() and (self.headers.get("Overwrite") or "").upper() != "T":
            self.send_plain(412, "Destination already exists.")
            return
        if not target.parent.is_dir():
            self.send_plain(409, "Parent folder does not exist.")
            return
        if source.is_dir():
            try:
                target.resolve().relative_to(source.resolve())
                self.send_plain(403, "Cannot move a folder into itself.")
                return
            except (OSError, ValueError):
                pass
        try:
            with self.server.quota_lock:
                if self.server.active_uploads:
                    raise ValueError("An upload is in progress.")
                shutil.move(str(source), str(target))
        except (OSError, ValueError):
            self.send_plain(409, "Cannot move this path. Refresh and retry after uploads finish.")
            return
        extra = {}
        try:
            extra["ETag"] = file_version(target.stat())
        except OSError:
            pass
        self.send_plain(201, "Moved.", extra)

    def do_COPY(self) -> None:
        self.not_allowed()

    def do_MVPCREATE(self):
        if not self.config.get("admin") or urlsplit(self.path).path != management.PANEL:
            self.not_allowed()
            return
        if not self.authorized():
            return
        if self.user != self.config["admin"] or self.vault_key or self.headers.get("Origin") or self.sealed:
            self.send_plain(403, "Administrator access required.")
            return
        try:
            name = base64.b64decode(self.headers.get("Vault-Name", ""), validate=True).decode()
            with self.server.quota_lock:
                management.change(self, dict(action="create", mode="wrapped", name=name,
                    client_id=self.headers.get("Vault-Id", ""), keybox=self.headers.get("Vault-Keybox", "")))
        except (ValueError, OSError) as error:
            self.send_plain(409, str(error))
            return
        self.send_plain(201, "Created")

    def do_POST(self) -> None:
        if self.config.get("admin") and urlsplit(self.path).path == management.PANEL:
            management.dispatch(self)
            return
        self.not_allowed()

    def do_LOCK(self) -> None:
        self.not_allowed()

    def do_UNLOCK(self) -> None:
        self.not_allowed()


class NetworkDavServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True
    tls_context: ssl.SSLContext | None = None

    def __init__(self, *args, **kwargs):
        self.quota_lock = threading.Lock()
        self.reserved_bytes = 0
        self.sessions = {}
        self.web_sessions = {}
        self.active_uploads = 0
        super().__init__(*args, **kwargs)

    def process_request_thread(self, request, client_address):
        # A slow TLS handshake must never block the listener's accept loop.
        request.settimeout(15)
        if self.tls_context is not None:
            try:
                request = self.tls_context.wrap_socket(request, server_side=True)
            except OSError:
                request.close()
                return
        request.settimeout(60)
        super().process_request_thread(request, client_address)


def serve(args: argparse.Namespace) -> int:
    root = Path(args.root).expanduser().resolve()
    if not root.is_dir():
        raise SystemExit(f"Root folder does not exist: {root}")
    if args.quota_gb is not None and args.quota_gb <= 0:
        raise SystemExit("--quota-gb must be a positive whole number")
    if args.writable and args.anonymous:
        raise SystemExit("--writable requires authentication. Remove --anonymous.")
    users = load_users(args.users_file)
    add_plain_users(users, args.user)
    if not users and not args.anonymous:
        raise SystemExit("No users configured. Add --users-file or --user, or pass --anonymous.")
    if not args.cert and not args.plain:
        raise SystemExit("TLS certificate required: pass --cert and --key (or --plain on loopback only).")
    if args.plain and not is_loopback(args.bind) and not args.allow_insecure:
        raise SystemExit("Refusing plaintext HTTP on a non-loopback address; use --cert/--key or --allow-insecure.")
    if bool(args.cert) != bool(args.key):
        raise SystemExit("Pass both --cert and --key.")
    dummy_hash = hash_password(secrets.token_urlsafe(16))
    handler = WebDavHandler
    server = NetworkDavServer((args.bind, args.port), handler)
    server.config = {  # type: ignore[attr-defined]
        "root": root,
        "users": users,
        "anonymous": args.anonymous,
        "writable": args.writable,
        "quota_bytes": (args.quota_gb or 0) * 1_000_000_000,
        "dummy_hash": dummy_hash,
    }
    if args.admin_user:
        if not args.cert and not is_loopback(args.bind):
            raise SystemExit("Server administration requires HTTPS outside loopback")
        management.enable(server.config, args.admin_user)
    elif (root / management.PRIVATE / "vaults.json").exists():
        raise SystemExit("Managed vaults require --admin-user")
    scheme = "http"
    if args.cert and args.key:
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.minimum_version = ssl.TLSVersion.TLSv1_2
        context.load_cert_chain(certfile=args.cert, keyfile=args.key)
        server.tls_context = context
        scheme = "https"
    host_for_url = "127.0.0.1" if args.bind in {"0.0.0.0", "::"} else args.bind
    print(f"{PROTOCOL_NAME} WebDAV server (uploads {'enabled' if server.config['writable'] else 'disabled'})", flush=True)
    print(f"Root: {root}", flush=True)
    print(f"Listening: {scheme}://{host_for_url}:{args.port}/", flush=True)
    print(f"Users: {', '.join(sorted(users)) if users else '(anonymous)'}", flush=True)
    if args.plain:
        print("WARNING: plaintext HTTP is enabled; passwords and files are not encrypted.", file=sys.stderr, flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nStopping.", flush=True)
    finally:
        server.server_close()
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="network_server", description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)

    hash_parser = sub.add_parser("hash-password", help="Print a users-file line for a password")
    hash_parser.add_argument("user")

    serve_parser = sub.add_parser("serve", help="Run the WebDAV server")
    serve_parser.add_argument("--root", required=True, help="Folder to expose")
    serve_parser.add_argument("--admin-user", help="Enable server settings and recoverable deletion for this account")
    serve_parser.add_argument("--quota-gb", type=int, help="Total file storage limit in decimal GB for the entire share")
    serve_parser.add_argument("--writable", action="store_true", help="Allow authenticated users to create files and folders")
    serve_parser.add_argument("--bind", default="0.0.0.0", help="Bind address (default 0.0.0.0)")
    serve_parser.add_argument("--port", type=int, default=8443, help="Port (default 8443)")
    serve_parser.add_argument("--users-file", help="Lines of user:scrypt$... produced by hash-password")
    serve_parser.add_argument("--user", action="append", default=[], help="USER:PASSWORD (dev/simple setups)")
    serve_parser.add_argument("--anonymous", action="store_true", help="Allow unauthenticated reads (not recommended)")
    serve_parser.add_argument("--cert", help="TLS certificate PEM")
    serve_parser.add_argument("--key", help="TLS private key PEM")
    serve_parser.add_argument("--plain", action="store_true", help="Disable TLS (loopback only)")
    serve_parser.add_argument("--allow-insecure", action="store_true",
                              help="Explicitly allow plaintext HTTP on a non-loopback address")
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.command == "hash-password":
        password = getpass.getpass("Password: ")
        if not password:
            raise SystemExit("Password cannot be empty.")
        confirm = getpass.getpass("Confirm password: ")
        if password != confirm:
            raise SystemExit("Passwords do not match.")
        print(f"{args.user}:{hash_password(password)}")
        return 0
    if args.command == "serve":
        return serve(args)
    parser.print_help()
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
