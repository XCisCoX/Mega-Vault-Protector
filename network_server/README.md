# Mega Vault network-directory server

Standalone, read-only WebDAV-over-HTTPS server for running on your Ubuntu
server. Python 3.12 **standard library only** — no pip packages, no venv.
Separate from `sync_server/` (which is the protocol-4 encrypted sync relay).

The desktop app can also connect to any standard WebDAV server (Nextcloud,
nginx, Apache, Caddy), but this executable is the self-hosted server-side piece
for "Network" locations in the left pane.

## What it supports

- `OPTIONS`, `HEAD`, `GET`, `PROPFIND` (Depth 0/1) — read-only WebDAV
- Basic authentication with scrypt password hashes (`hash-password`)
- TLS required; plaintext is refused on non-loopback addresses
- Path traversal / symlink escape protection inside the configured root
- Directory listing, file metadata and streaming downloads

`PUT`, `DELETE`, `MKCOL`, `MOVE`, `COPY` return `405` (read-only by design).

## Quick start on Ubuntu

```bash
# 1. Copy the package to the server
sudo mkdir -p /opt/mvp-network/network_server /srv/share /etc/mvp-network
sudo cp -r network_server/* /opt/mvp-network/network_server/

# 2. Create a user (scrypt hash; typed password is not stored or passed on the CLI)
cd /opt/mvp-network
sudo python3 -m network_server hash-password alice | sudo tee /etc/mvp-network/users.txt

# 3. TLS certificate (either Let's Encrypt / your existing cert, or self-signed)
sudo openssl req -x509 -newkey rsa:2048 -nodes -days 3650 \
  -keyout /etc/mvp-network/key.pem -out /etc/mvp-network/cert.pem \
  -subj "/CN=your-server-hostname-or-ip"
sudo chmod 600 /etc/mvp-network/key.pem /etc/mvp-network/users.txt

# 4. Test run
sudo python3 -m network_server serve \
  --root /srv/share \
  --users-file /etc/mvp-network/users.txt \
  --bind 0.0.0.0 --port 8443 \
  --cert /etc/mvp-network/cert.pem --key /etc/mvp-network/key.pem
```

### Single-file executable (optional)

Build a self-contained executable zipapp on any machine with Python 3.12:

```bash
python3 -m zipapp network_server -o mvp-network-server -p "/usr/bin/env python3"
chmod +x mvp-network-server
sudo cp mvp-network-server /usr/local/bin/
```

Then run `mvp-network-server serve --root /srv/share ...` (same arguments).

### systemd

A ready unit is in `network_server/deployment/mvp-network-server.service`:

```bash
sudo cp network_server/deployment/mvp-network-server.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now mvp-network-server
journalctl -u mvp-network-server -f
```

### Firewall

Open only the chosen HTTPS port, e.g.:

```bash
sudo ufw allow 8443/tcp
```

(If you have a domain and reverse proxy/Caddy, put TLS there and point Caddy
at `http://127.0.0.1:8443` using `--plain` — loopback plaintext is allowed.)

## Client connection

In the desktop app:

1. Left pane → **Network** → **+**
2. Choose **WebDAV (HTTPS)**
3. Server: `https://YOUR_SERVER:8443` (optional folder path)
4. User name/password from the hash-password step
5. For a self-signed certificate, tick **Allow self-signed certificate for this server**
6. Choose **Remember my credentials (kept by the OS credential store)** or leave it
   for session-only credentials.

The client browses directories, opens files via cache, saves them locally, or
imports them into the open vault folder. It never uploads or modifies remote files.

> Plain `http://` is accepted by the desktop client only for loopback and by the
> server only on loopback unless `--allow-insecure` is explicitly passed.
