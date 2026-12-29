"""Build the network-directory server as a single-file executable zipapp.

    python3 scripts/package-network-server-release.py --output mvp-network-server

The resulting file is a runnable Python 3.12 program (shebang + zipapp):

    chmod +x mvp-network-server
    ./mvp-network-server serve --root /srv/share --users-file users.txt \
        --cert cert.pem --key key.pem --bind 0.0.0.0 --port 8443

It provides WebDAV over TLS with optional --writable uploads and uses only the Python standard library.
"""
import argparse
from pathlib import Path
import zipapp
import sys


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, default=Path(__file__).resolve().parent.parent,
                        help='repository root containing network_server/')
    parser.add_argument('--output', type=Path, default=Path('mvp-network-server'),
                        help='output executable path')
    args = parser.parse_args(argv)
    package = args.source.resolve() / 'network_server'
    if not (package / '__main__.py').is_file():
        raise SystemExit('missing %s' % (package / '__main__.py'))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    zipapp.create_archive(package, target=args.output,
                          interpreter='/usr/bin/env python3', compressed=True)
    args.output.chmod(0o755)
    print('built %s (%d bytes)' % (args.output, args.output.stat().st_size))
    return 0


if __name__ == '__main__':
    sys.exit(main())
