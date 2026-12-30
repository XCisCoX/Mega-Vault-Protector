"""Opt-in management for the authenticated owner of a Mega Vault share."""
from datetime import datetime, timezone
from html import escape
import json
import time
from http.cookies import SimpleCookie
from pathlib import Path
import secrets
import shutil
from urllib.parse import parse_qs, quote, urlsplit

PRIVATE = ".mvp-private"
PANEL = "/.mvp-private/manage"


def hidden(name):
    name = name.casefold()
    return name == PRIVATE or name.startswith(".mvp-part-")


def write_json(path, data):
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(data), encoding="utf-8")
    tmp.replace(path)


def enable(config, user):
    if config["anonymous"] or user not in config["users"]:
        raise SystemExit("--admin-user must name a configured, authenticated account")
    state = config["root"] / PRIVATE
    if state.is_symlink() or (state.exists() and not (state / "settings.json").is_file()):
        raise SystemExit("Reserved management path already exists")
    state.mkdir(mode=0o700, exist_ok=True)
    trash = state / "trash"
    if trash.is_symlink():
        raise SystemExit("Invalid trash folder")
    trash.mkdir(mode=0o700, exist_ok=True)
    settings = state / "settings.json"
    if not settings.exists():
        write_json(settings, {"quota_bytes": config["quota_bytes"], "writable": config["writable"]})
    saved = json.loads(settings.read_text(encoding="utf-8"))
    config.update(admin=user, state=state, csrf=secrets.token_urlsafe(32),
                  quota_bytes=saved["quota_bytes"], writable=saved["writable"])


def catalog(config):
    path = config["state"] / "vaults.json"
    return json.loads(path.read_text(encoding="utf-8")) if path.exists() else {}


def scope(config, key):
    if key == "library":
        return config
    base = config["state"] / "vaults" / key
    root = base / "files"
    if base.parent.is_symlink() or base.is_symlink() or root.is_symlink() or not root.is_dir():
        raise ValueError("Vault storage unavailable.")
    return dict(config, root=root, state=base)


def manage_vault(handler, fields):
    cfg = handler.config
    records = catalog(cfg)
    key = fields.get("id", "")
    action = fields["action"]
    name = fields.get("name", "").strip()
    if action in ("create", "rename"):
        if not name or len(name) > 80 or not name.isprintable() or any(c in name for c in "/\\:"):
            raise ValueError("Choose a vault name of up to 80 characters without path separators.")
        if any(v["name"].casefold() == name.casefold() for i, v in records.items() if i != key):
            raise ValueError("That vault name is already in use.")
    if action == "create":
        if fields.get("mode") == "wrapped" and any(not v.get("sealed") for v in records.values()):
            raise ValueError("Migrate the existing share before creating an encrypted vault.")
        if key or len(records) >= 500:
            raise ValueError("Cannot create this vault.")
        requested = fields.get("client_id")
        if requested and not records:
            raise ValueError("Refresh the vault list and retry.")
        if requested and (len(requested) != 32 or any(c not in "0123456789abcdef" for c in requested)
                          or requested in records):
            raise ValueError("Refresh the vault list and retry.")
        key = requested or (secrets.token_hex(16) if records else "library")
        if any(v.get("sealed") for v in records.values()) or fields.get("mode") in ("sealed", "wrapped"):
            if not records and any(not hidden(item.name) for item in cfg["root"].iterdir()):
                raise ValueError("Migrate existing files on a trusted PC before enabling encrypted storage.")
            record = {"name": name, "sealed": True}
            if fields.get("keybox") or fields.get("mode") == "wrapped" or requested:
                box = fields.get("keybox", "")
                if len(box) != 152 or any(c not in "0123456789abcdef" for c in box):
                    raise ValueError("Create a vault password in an HTTPS browser or the Windows app.")
                record["keybox"] = box
        else:
            record = {"name": name, "hash": handler.hash_vault(fields.get("password", ""))}
        if key != "library":
            base = cfg["state"] / "vaults" / key
            if base.parent.is_symlink():
                raise ValueError("Invalid vault storage.")
            base.mkdir(parents=True, mode=0o700)
            (base / "files").mkdir(mode=0o700)
            (base / "trash").mkdir(mode=0o700)
        records[key] = record
    else:
        record = records[key]
        if action == "rename":
            record["name"] = name
        elif action == "restore-vault":
            record.pop("removed", None)
        elif record.get("sealed") and action == "remove":
            if fields.get("confirm") != "yes":
                raise ValueError("Confirm removal first.")
            record["removed"] = True
        elif record.get("sealed"):
            raise ValueError("Open encrypted vaults in the desktop app.")
        elif action in ("remove", "password"):
            if not handler.check_vault(fields.get("current", ""), record["hash"]):
                raise ValueError("Incorrect vault password.")
            if action == "remove":
                record["removed"] = True
            else:
                record["hash"] = handler.hash_vault(fields.get("password", ""))
        else:
            raise ValueError("Unknown action.")
    write_json(cfg["state"] / "vaults.json", records)
    if action in ("remove", "password"):
        for sessions in (handler.server.sessions, handler.server.web_sessions):
            for token, session in list(sessions.items()):
                if session[1] == key:
                    del sessions[token]


def vault_panel(handler, form):
    records = catalog(handler.config)
    secret = '<input type="password" name="password" autocomplete="new-password" minlength="8" required placeholder="New vault password">'
    current = '<input type="password" name="current" autocomplete="off" required placeholder="Current vault password">'
    rows = []
    for key, record in records.items():
        name = escape(record["name"])
        start = form + f'<input type="hidden" name="id" value="{key}">'
        if record.get("removed"):
            rows.append(f'<div class="row">{name} · Removed{start}<button name="action" value="restore-vault">Restore vault</button></form></div>')
            continue
        used = size(handler.used_bytes(scope(handler.config, key)["root"]))
        if record.get("sealed"):
            rows.append(f"""<div class="row"><strong>{name}</strong><span>{used} · Client encrypted</span>
            <details><summary>Manage</summary>
            {start}<input name="name" maxlength="80" required value="{name}"><button name="action" value="rename">Rename</button></form>
            {start}<input type="hidden" name="confirm" value="yes"><small>Archived vaults can be restored and still use storage.</small>
            <button class="danger" name="action" value="remove">Remove vault</button></form></details></div>""")
            continue
        rows.append(f"""<div class="row"><strong>{name}</strong><span>{used}</span>
        <details><summary>Open files</summary>{start}{current}<button name="action" value="open">Unlock files and Trash</button></form></details>
        <details><summary>Manage</summary>
        {start}<input name="name" maxlength="80" required value="{name}"><button name="action" value="rename">Rename</button></form>
        {start}{current}{secret}<button name="action" value="password">Change password</button></form>
        {start}{current}<button class="danger" name="action" value="remove">Remove vault</button></form>
        <small>Removed vaults keep their files and count toward storage. Restore here.</small></details></div>""")
    if any(v.get("sealed") for v in records.values()) or (not records and not any(not hidden(i.name) for i in handler.config["root"].iterdir())):
        return f"""<section><h2>Vaults</h2><p>Set the encryption password in the Windows app when you first open a new vault.
        The server cannot recover the password, display files or generate thumbnails.</p>{''.join(rows)}
        {form}<input type="hidden" name="mode" value="sealed"><div class="line"><input name="name" placeholder="Vault name" maxlength="80" required>
        <button name="action" value="create">Create vault</button></div></form></section>"""
    hint = ("Select a vault in the desktop app and enter its password each time you open it."
            if records else "Set a name and password for the existing share. All current files stay in place. Older clients will require an update.")
    return f"""<section><h2>Vaults</h2><p>{hint}</p>{''.join(rows)}
        <p>Vault passwords control access. Files are stored as ordinary files on this server. Use at least 8 characters and keep your password safe.</p>
        {form}<div class="line"><input name="name" placeholder="Vault name" maxlength="80" required>{secret}
        <button name="action" value="create">{"Create vault" if records else "Protect existing share"}</button></div></form></section>"""


def local_path(root, relative):
    parts = relative.split("/")
    if any(not p or p in {".", ".."} or hidden(p) or "\\" in p or ":" in p or "\x00" in p
           for p in parts):
        raise ValueError("Invalid path.")
    path = root.joinpath(*parts)
    if path.resolve() != path or not path.is_relative_to(root):
        raise ValueError("Links cannot be managed here.")
    return path


def move_to_trash(config, relative):
    source = local_path(config["root"], relative)
    if not source.exists():
        raise ValueError("This item no longer exists.")
    slot = config["state"] / "trash" / secrets.token_hex(16)
    slot.mkdir(mode=0o700)
    try:
        write_json(slot / "entry.json", {"name": relative,
                   "date": datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M UTC")})
        source.rename(slot / "data")
    except Exception:
        if not (slot / "data").exists():
            shutil.rmtree(slot, ignore_errors=True)
        raise


def change(handler, fields):
    cfg = handler.config
    action = fields.get("action")
    if action == "save":
        value = fields.get("limit", "")
        if not value.isascii() or not value.isdigit() or not 1 <= int(value) <= 1000000:
            raise ValueError("Choose a whole number of GB between 1 and 1,000,000.")
        limit = int(value) * 1_000_000_000
        if limit < handler.used_bytes() + handler.server.reserved_bytes:
            raise ValueError("The limit must cover current files and active uploads.")
        settings = {"quota_bytes": limit, "writable": fields.get("uploads") == "on"}
        write_json(cfg["state"] / "settings.json", settings)
        cfg.update(settings)
        return
    if handler.server.active_uploads:
        raise ValueError("Wait for the current upload to finish.")
    if action in {"create", "rename", "password", "remove", "restore-vault"}:
        manage_vault(handler, fields)
        return
    if not handler.vault_key and catalog(cfg):
        raise ValueError("Open the vault before managing files.")
    if action == "trash":
        move_to_trash(cfg, fields["name"])
        return
    key = fields.get("id", "")
    if len(key) != 32 or any(c not in "0123456789abcdef" for c in key):
        raise ValueError("Invalid trash item.")
    slot = cfg["state"] / "trash" / key
    if slot.is_symlink() or not (slot / "data").exists():
        raise ValueError("The item is no longer in Trash.")
    if action == "restore":
        relative = json.loads((slot / "entry.json").read_text(encoding="utf-8"))["name"]
        target = local_path(cfg["root"], relative)
        if target.exists():
            raise ValueError("A file or folder already has that name.")
        if not target.parent.is_dir():
            raise ValueError("Restore or recreate the parent folder first.")
        limit = cfg["quota_bytes"]
        data = slot / "data"
        amount = handler.used_bytes(data) if data.is_dir() else data.stat().st_size
        if limit and handler.used_bytes() + amount > limit:
            raise ValueError("Increase the storage limit before restoring this item.")
        (slot / "data").rename(target)
    elif action != "purge" or fields.get("confirm") != "yes":
        raise ValueError("Confirm permanent deletion first.")
    shutil.rmtree(slot)


def web_scope(handler, fields):
    cfg = handler.server.config
    sessions = handler.server.web_sessions
    cookie = SimpleCookie()
    cookie.load(handler.headers.get("Cookie", ""))
    token = cookie["mvpVault"].value if "mvpVault" in cookie else ""
    action = fields.get("action")
    if action in ("open", "close"):
        if action == "open":
            key = fields["id"]
            record = catalog(cfg)[key]
            if record.get("sealed") or record.get("removed") or not handler.check_vault(fields.get("current", ""), record["hash"]):
                raise ValueError("Incorrect vault password or unavailable vault.")
            sessions.pop(token, None)
            token = secrets.token_urlsafe(32)
            if len(sessions) >= 128:
                sessions.pop(next(iter(sessions)))
            sessions[token] = (handler.user, key, time.monotonic() + 900)
        else:
            sessions.pop(token, None)
            token = ""
        secure = "; Secure" if handler.server.tls_context else ""
        return f"mvpVault={token}; Path={PANEL}; HttpOnly; SameSite=Strict; Max-Age={900 if token else 0}{secure}"
    session = sessions.get(token)
    if session and session[0] == handler.user and session[2] > time.monotonic():
        key = session[1]
        handler.vault_key = key
        handler._scope = scope(cfg, key)
        handler.vault_name = catalog(cfg)[key]["name"]
        if action and action not in {"trash", "restore", "purge"}:
            raise ValueError("Close the vault to manage server settings.")
    return None


def dispatch(handler):
    cfg = handler.config
    handler.close_connection = True
    if not handler.authorized():
        return
    if getattr(handler, "vault_key", None) or not cfg.get("admin") or handler.user != cfg["admin"]:
        handler.send_plain(403, "Administrator access required.")
        return
    try:
        if handler.command == "POST":
            lengths = handler.headers.get_all("Content-Length", [])
            if ("Transfer-Encoding" in handler.headers or len(lengths) != 1
                    or not 0 < int(lengths[0]) <= 32768
                    or handler.headers.get_content_type() != "application/x-www-form-urlencoded"):
                raise ValueError("Invalid form.")
            data = handler.rfile.read(int(lengths[0])).decode()
            fields = {k: v[0] for k, v in parse_qs(data, max_num_fields=12).items()}
            if not secrets.compare_digest(fields.get("csrf", "").encode(), cfg["csrf"].encode()):
                handler.send_plain(403, "Reload the settings page and try again.")
                return
            with handler.server.quota_lock:
                cookie = web_scope(handler, fields)
                if not cookie:
                    change(handler, fields)
            handler.send_response(303)
            if cookie:
                handler.send_header("Set-Cookie", cookie)
            handler.send_header("Location", PANEL)
            handler.send_header("Content-Length", "0")
            handler.send_header("Connection", "close")
            handler.end_headers()
            return
        folder = parse_qs(urlsplit(handler.path).query).get("folder", [""])[0]
        with handler.server.quota_lock:
            web_scope(handler, {})
            body = render(handler, folder).encode()
    except KeyError:
        handler.send_plain(409, "The vault or item is unavailable. Reload the page.")
        return
    except ValueError as error:
        handler.send_plain(409, str(error))
        return
    except OSError:
        handler.send_plain(409, "Could not complete the operation. Refresh and retry.")
        return
    handler.send_response(200)
    handler.send_header("Content-Type", "text/html; charset=utf-8")
    handler.send_header("Content-Length", str(len(body)))
    handler.send_header("Cache-Control", "no-store")
    handler.send_header("X-Content-Type-Options", "nosniff")
    handler.send_header("Referrer-Policy", "no-referrer")
    handler.send_header("Content-Security-Policy",
                        f"default-src 'none'; script-src 'nonce-{cfg['csrf']}'; style-src 'unsafe-inline'; frame-ancestors 'none'; form-action 'self'; base-uri 'none'")
    handler.send_header("Connection", "close")
    handler.end_headers()
    handler.wfile.write(body)


def size(n):
    for unit in ["B", "KB", "MB", "GB", "TB"]:
        if n < 1000 or unit == "TB":
            return f"{n:g} {unit}" if unit == "B" else f"{n:.2f} {unit}"
        n /= 1000


def render(handler, folder):
    cfg = handler.config
    root = cfg["root"]
    records = {} if handler.vault_key else catalog(cfg)
    if not handler.vault_key and (any(r.get("sealed") for r in records.values()) or
            (not records and not any(not hidden(f.name) for f in root.iterdir()))):
        if __package__:
            from . import dashboard
        else:
            import dashboard
        return dashboard.render(handler, records, size)
    if records:
        folder = ""
    path = local_path(root, folder) if folder else root
    limit = cfg["quota_bytes"]
    used = handler.used_bytes() + handler.server.reserved_bytes
    total = size(limit) if limit else "Unlimited"
    percent = min(100, used * 100 / limit) if limit else 0
    checked = "checked" if cfg["writable"] else ""
    form = f'<form method="post" action="{PANEL}"><input type="hidden" name="csrf" value="{cfg["csrf"]}">'
    rows = []
    if folder:
        rows.append(f'<a href="?folder={quote(folder.rpartition("/")[0])}">← Parent folder</a>')
    for item in sorted([] if records else path.iterdir(), key=lambda p: (not p.is_dir(), p.name.casefold())):
        if hidden(item.name) or item.is_symlink():
            continue
        rel = item.relative_to(root).as_posix()
        label = escape(item.name)
        if item.is_dir():
            label = f'<a href="?folder={quote(rel)}">▸ {label}</a>'
        else:
            label += f' <small>{size(item.stat().st_size)}</small>'
        rows.append(f'<div class="row"><span>{label}</span>{form}<input type="hidden" name="name" value="{escape(rel)}">'
                    '<button class="danger" name="action" value="trash">Move to Trash</button></form></div>')
    deleted = []
    for slot in ([] if records else (cfg["state"] / "trash").iterdir()):
        if slot.is_symlink() or not (slot / "data").exists():
            continue
        entry = json.loads((slot / "entry.json").read_text(encoding="utf-8"))
        deleted.append(f'<div class="row"><span>{escape(entry["name"])}<br><small>{escape(entry["date"])}</small></span>'
                       f'{form}<input type="hidden" name="id" value="{escape(slot.name)}">'
                       '<button name="action" value="restore">Restore</button>'
                       '<details><summary>Delete forever</summary><label><input type="checkbox" name="confirm" value="yes"> I understand this cannot be undone</label>'
                       '<button class="danger" name="action" value="purge">Delete permanently</button></details></form></div>')
    header = f"""<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Mega Vault · Vault manager</title><style>{STYLE}</style><main>
<header>MEGA VAULT <span>Signed in as {escape(handler.user)}</span></header>
"""
    if handler.vault_key:
        header += f'<h1>{escape(handler.vault_name)}</h1>{form}<button name="action" value="close">Lock and return to vaults</button></form>'
    else:
        header += f"""<h1>Vault manager</h1>{vault_panel(handler, form)}<section><h2>Storage</h2>
<div class="line"><strong>{size(used)} used</strong><span>{total} limit</span></div>
<div class="bar"><div style="width:{percent:.3f}%"></div></div>
<p>{size(max(0,limit-used))+" available" if limit else "No storage limit"} · {handler.server.active_uploads} active uploads</p>
{form}<div class="line"><label>Storage limit <input type="number" name="limit" min="1" max="1000000" required value="{limit//10**9 or ''}"> GB</label>
<label><input type="checkbox" name="uploads" {checked}> Allow uploads</label>
<button name="action" value="save">Save changes</button></div></form></section>
"""
    if records:
        return header + "</main></html>"
    return header + f"""
<section><h2>Files</h2><p>Library / {escape(folder)}</p>{''.join(rows) or "Empty folder"}</section>
<section><h2>Trash</h2><p>{size(handler.used_bytes(cfg["state"] / "trash"))} on disk · Excluded from the share limit. Items stay here until permanently deleted.</p>
{''.join(deleted) or "Trash is empty"}</section></main></html>"""


STYLE = """
:root{color-scheme:dark;font:15px/1.5 'Segoe UI',system-ui,sans-serif;background:#101319;color:#f2f5fc}
main{max-width:860px;margin:5vh auto;padding:0 16px}header,.line,.row{display:flex;align-items:center;justify-content:space-between;gap:12px;flex-wrap:wrap}
header{color:#8fbdff;font-weight:650;letter-spacing:1.5px;font-size:12px}header span{letter-spacing:0;color:#a6b0c1}
h1{font-size:30px;letter-spacing:-.7px}h2{font-size:19px;margin:0 0 12px}
section{padding:22px;border-radius:16px;background:#1a202b;border:1px solid #303846;margin:16px 0}
p,small{color:#aebbd0}small{margin-left:6px}.row{padding:12px 0;border-top:1px solid #333c4b}
span,p,a{overflow-wrap:anywhere}a{color:#96c7ff;text-decoration:none}a:hover{text-decoration:underline}
input,button{font:inherit;border:1px solid #455268;border-radius:8px;padding:7px 12px}input[type=number]{width:90px;background:#111720}
form{margin:8px 0}input{background:#111720;color:inherit;max-width:100%;box-sizing:border-box}
details[open]{flex-basis:100%}details form{display:flex;gap:8px;flex-wrap:wrap}
details summary{color:#96c7ff}small{display:block;color:#a6b0c1}
button,summary{cursor:pointer}button{background:#96c7ff;color:#081526;font-weight:600}button:hover{filter:brightness(1.13)}
.danger{background:#38252e;color:#ffb6bc;border-color:#603944}summary{color:#ffb6bc;margin-top:8px}
.bar{margin-top:12px;border-radius:9px;overflow:hidden;background:#374256}.bar div{height:7px;background:#8fc0ff}
"""
