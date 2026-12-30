# Mega Vault network-directory server

Extract the entire Server ZIP. From the extracted directory run
`python3 -m network_server serve --help` to check the installation.
For a new encrypted vault follow **Quick start on Ubuntu**, then open
`https://YOUR_SERVER:8443/.mvp-private/manage` as the administrator.

For upgrades, back up the complete share including hidden files. Replace
the application package, keep your users file, TLS keys and service options,
then restart the service. Keep application files outside the data directory.

Standalone WebDAV-over-HTTPS server for running on your Ubuntu
server. Python 3.12 **standard library only** — no pip packages, no venv.
Separate from `sync_server/` (which is the protocol-4 encrypted sync relay).

The desktop app can also connect to any standard WebDAV server (Nextcloud,
nginx, Apache, Caddy), but this executable is the self-hosted server-side piece
for "Network" locations in the left pane.

## What it supports

- `OPTIONS`, `HEAD`, `GET`, `PROPFIND` (Depth 0/1), byte ranges (`Range` / `If-Range` / `206`)
- Basic authentication with scrypt password hashes (`hash-password`)
- TLS required; plaintext is refused on non-loopback addresses
- Path traversal / symlink escape protection inside the configured root
- Directory listing, ETags, quotas, file metadata and streaming downloads
- Progressive media: authenticated range requests let the desktop player start,
  seek and read ahead without downloading the whole file first
- Optional server-side thumbnails (`X-MVP-Thumbnail: 320` on `GET`) when
  `ffmpeg` is installed on the server. The capability is advertised in
  `PROPFIND`; without FFmpeg the desktop generates thumbnails from ranges

### Enable uploads

The default is read-only. Add `--writable` to the server's `serve` command
to let every authenticated account create files (PUT) and folders (MKCOL).
With systemd, update the installed service's ExecStart command, then run
`sudo systemctl daemon-reload` and `sudo systemctl restart mvp-network-server`.
Use a dedicated share with write permissions and hard link support.
Anonymous uploads and unconditional overwrites are disabled. Only the
configured admin can delete files, move files or edit existing notes and
records. GET and PUT return an ETag. To replace a file, send its current ETag
in If-Match. A stale edit returns HTTP 412 and leaves the newer file untouched.

When the server runs with `--admin-user` and `--writable`, that owner can also
`MOVE` files and folders (rename or move) without overwriting an existing
destination. Regular writable users can still copy, but cannot move or delete.
`DELETE` and `MVPTRASH` require the admin account. Deletion is refused while an
upload is in progress.

In **Settings → Network**, internal viewing and automatic previews are on by
default. Cloud folders render their listing immediately and load thumbnails
in the background, prioritizing visible rows with bounded concurrency. The
desktop caches thumbnails in memory and (when enabled) as OS-protected files
keyed by the file version, so a remote change invalidates the cached preview.
Videos stream in the built-in player through authenticated byte ranges with
seeking, read-ahead, buffering indicators and reconnect retries. Cloud music
uses the shared music player with queue, shuffle, repeat, artwork and metadata.
Images, PDFs, text, notes and records open in the built-in viewers; notes and
text save with `If-Match` conflict detection. When a server does not support
ranges or a format cannot stream, the desktop falls back to an encrypted
temporary download. Opening a copy in a system app does not sync edits back to
the share.

The transfer panel shows cloud uploads, downloads, copies, moves, imports and
deletes next to phone copies: current file, file counts, bytes, real
percentage, speed, ETA, pause/resume, cancel and retry. Vault-to-cloud and
cloud-to-vault transfers stream without plaintext staging. Moves verify the
destination before removing the source. Ctrl+C/Ctrl+V/Ctrl+X, drag and drop,
and the context menu work between Windows files, the local vault and cloud
folders.

Managed encrypted vaults use the desktop vault engine. The PC encrypts file
contents and the catalog containing file and folder names before upload.
The server stores index.mvp and opaque .vvp packages. Vault labels, sizes,
object counts and activity times remain visible. Ordinary WebDAV shares and
legacy password-protected shares store readable files.

### Limit storage

Add `--quota-gb 5` to the server command for a 5 GB limit shared across all
accounts and folders under the configured root. Use a positive whole number
of decimal GB (1 GB = 1,000,000,000 bytes). Omit the option for no application
limit. With systemd, change the value in the service's ExecStart line, reload
systemd and restart the service. Only the server administrator sets this limit.

The Library footer shows used, total and free storage after a directory refresh.
Usage counts regular file contents, including existing files. Active uploads
reserve their full size until completion or disconnect. Refresh the folder
to see the updated amount. Reducing the limit
does not delete files. Writes outside the server are not constrained by this
option. Uploads over the limit get HTTP 507. WebDAV clients can request
`quota-used-bytes` and `quota-available-bytes` on any folder.

### Vault manager

Sign in at https://YOUR_SERVER/.mvp-private/manage with the configured
administrator account. Select **New vault** in the HTTPS manager or under
the connected server in **Network** in the Windows client. Enter a name and
confirm a unique vault password of at least 12 characters. Save it offline.
The browser or PC generates a random 32-byte secret. PBKDF2-HMAC-SHA256
(600,000 rounds with a random 16-byte salt) derives an AES-256-GCM wrapping
key. Only the salt, nonce, wrapped secret and tag go to the server. The first
desktop unlock initializes the encrypted catalog. Existing migrated vaults
continue to use their original local keys. Keep vaults.json with the backups
because new vaults need their wrapped keys to unlock.

Use a trusted browser and server for web creation because the server serves
the password form and its JavaScript. For an untrusted host use the installed
desktop client. The web manager supports rename, archive and restore.
Archived vaults still count toward quota.

In Network, select a vault under the server and unlock it locally. Each
unlock fetches the encrypted catalog. The PC caches encrypted packages when
read, including small image previews. Allow room for opened files until lock.
The server hashes incoming ciphertext during upload. The client checks the
SHA-256 receipt against the package identifier before committing the catalog.
Older servers use full read-back verification. Switching vaults
preserves the session. Locking the library clears sessions. Older versions
of encrypted packages can continue to occupy storage after edits or deletes.

Legacy **Protect existing share** uses server-side password checks and leaves
existing files readable. The encrypted client refuses these vaults. Migration
requires a verified backup and client-side encryption of existing files.
Back up the entire share including .mvp-private and keep keys separately.

### Server settings and Trash

Add `--admin-user admin` to enable management for a named WebDAV user.
This requires authentication and HTTPS outside loopback. Install the entire
`network_server` package, including `management.py`. Use a dedicated share
and reserve `.mvp-private` for the server.

Open **+ → Server settings and Trash** inside the connected vault, or open
`https://YOUR_SERVER/.mvp-private/manage` and sign in with that WebDAV account.
The panel lets the owner set a quota, pause uploads, browse folders, move
items to Trash, restore them, and permanently delete individual trashed items.
File management is paused during active uploads. Refresh the Library with F5
after making changes in the browser.

On first launch the command-line quota and upload flags initialize
`.mvp-private/settings.json`. Saved settings then take precedence after
restarts. The server excludes its private directory from listings and
quota usage. Trash still consumes physical disk space until permanently
deleted. Keep the private directory in your backups. The admin account can
use WebDAV DELETE or the desktop's MVPTRASH command to move items to Trash.
Other users cannot delete or access settings.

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
  --admin-user alice --writable \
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

The sample unit in `network_server/deployment/mvp-network-server.service`
defaults to a read-only share. For managed vaults add `--admin-user alice --writable`
to its `ExecStart` command before installing it. Replace `alice` with your
administrator account.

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

1. In Library, add a network location with its HTTPS address, username and password.
2. Open the location and browse to the destination. Drag files or folders from
   Explorer, or use **+** to upload files, upload a folder or create a folder.
3. To copy between an unlocked local vault and the share, select files or folders,
   press **Ctrl+C**, open the destination and press **Ctrl+V**. You can also use
   the Copy and Paste commands in the context menu. Uploads send the original
   file contents. Local imports encrypt them in the destination vault. Locking
   clears the in-app selection.
4. Select files or folders and right-click **Download to…** to save them on
   your PC. **Import to vault…** copies them into the unlocked local vault.

> Plain `http://` is accepted by the desktop client only for loopback and by the
> server only on loopback unless `--allow-insecure` is explicitly passed.
