#!/usr/bin/env python3
"""A small receiver for scripts/report_upload.py: stores each zip under a new name, shows nothing back.

  python scripts/report_receiver.py [--dir reports] [--bind 127.0.0.1] [--port 8787] [--max-total-mb 2000]
                                    [--trusted-proxy 127.0.0.1 ...]

It speaks plain HTTP and listens on this machine only by default: to take reports from the internet put it behind a
web server that does https (nginx, Caddy) and forwards to it. Limits: 50 MB a report, 20 reports an hour per sender
address, and a total size after which it refuses.

Behind a proxy every request comes from the proxy's address, so the per-sender limit would become one limit for
everybody. With --trusted-proxy ADDRESS (repeatable) a request that comes from such an address is counted under the
last address in its X-Forwarded-For header that is not itself a trusted proxy (the one the proxy appended). Without the
option the header is ignored: anybody could write it. The proxy must set or append that header itself.

An upload is untrusted data. The receiver only checks that it is a readable zip of sane shape (at most 2000 entries, at
most 500 MB declared when unpacked, no absolute or ".." names, no encrypted entries) before storing it under a name it
makes up; it never unpacks anything. Whoever reads the reports must unpack them in a fresh folder with a tool that
refuses unsafe names, and must not trust the declared sizes (a zip bomb lies about them).
"""
import argparse
import io
import ipaddress
import posixpath
import secrets
import zipfile
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

MAX_BYTES = 50 * 1024 * 1024
PER_HOUR = 20
MAX_ENTRIES = 2000
MAX_UNPACKED = 500 * 1024 * 1024


def zip_problem(data):
    """Why these bytes are not an acceptable report zip, or None. Reads only the directory, never unpacks."""
    try:
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            infos = z.infolist()
    except (zipfile.BadZipFile, zipfile.LargeZipFile, OSError, ValueError, EOFError):
        return "not a zip"
    if not infos or len(infos) > MAX_ENTRIES:
        return "bad entry count"
    if sum(i.file_size for i in infos) > MAX_UNPACKED:
        return "too large when unpacked"
    for i in infos:
        name = i.filename.replace("\\", "/")
        if (name.startswith("/") or (len(name) > 1 and name[1] == ":") or ".." in posixpath.normpath(name).split("/")
                or "\0" in name):
            return "unsafe name"
        if i.flag_bits & 0x1:
            return "encrypted entry"
    return None


def sender_of(peer, forwarded, trusted):
    """The address a request counts under: the peer, or, when the peer is a trusted proxy, the last X-Forwarded-For
    address that is not a trusted proxy itself (a malformed value falls back to the peer)."""
    if peer not in trusted or not forwarded:
        return peer
    for part in reversed([p.strip() for p in forwarded.split(",")]):
        try:
            address = str(ipaddress.ip_address(part))
        except ValueError:
            return peer
        if address not in trusted:
            return address
    return peer


def make_server(folder, bind="127.0.0.1", port=8787, max_total=2000 * 1024 * 1024, trusted_proxies=()):
    trusted = {str(ipaddress.ip_address(a)) for a in trusted_proxies}
    folder = Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    seen = {}

    class Handler(BaseHTTPRequestHandler):
        timeout = 60

        def _answer(self, code, text):
            body = text.encode()
            self.send_response(code)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def _drain(self, length):
            """Reads and drops the unread request body. Answering and closing with it unread makes Windows reset the
            connection, and the sender then sees ConnectionAbortedError instead of the 429 / 507 answer."""
            while length > 0:
                chunk = self.rfile.read(min(length, 65536))
                if not chunk:
                    break
                length -= len(chunk)

        def do_POST(self):
            try:
                length = int(self.headers.get("Content-Length", ""))
            except ValueError:
                return self._answer(411, "length required")
            if not 0 < length <= MAX_BYTES:
                return self._answer(413, "too large")
            now = time.monotonic()
            sender = sender_of(self.client_address[0], self.headers.get("X-Forwarded-For", ""), trusted)
            recent = [t for t in seen.get(sender, []) if now - t < 3600]
            if len(recent) >= PER_HOUR:
                self._drain(length)
                return self._answer(429, "too many reports")
            if sum(p.stat().st_size for p in folder.glob("*.zip")) + length > max_total:
                self._drain(length)
                return self._answer(507, "full")
            data = self.rfile.read(length)
            if len(data) != length or not data.startswith(b"PK") or zip_problem(data):
                return self._answer(400, "not an acceptable zip")
            seen[sender] = recent + [now]
            name = time.strftime("%Y%m%d-%H%M%S-") + secrets.token_hex(4)
            (folder / f"{name}.zip").write_bytes(data)
            return self._answer(200, name)

        def do_GET(self):
            return self._answer(404, "nothing here")

    return ThreadingHTTPServer((bind, port), Handler)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--dir", default="reports")
    ap.add_argument("--bind", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8787)
    ap.add_argument("--max-total-mb", type=int, default=2000)
    ap.add_argument("--trusted-proxy", action="append", default=[], metavar="ADDRESS",
                    help="a reverse proxy whose X-Forwarded-For is believed (repeatable)")
    args = ap.parse_args(argv)
    server = make_server(args.dir, args.bind, args.port, args.max_total_mb * 1024 * 1024, args.trusted_proxy)
    print(f"reports go to {Path(args.dir).resolve()}; listening on {args.bind}:{args.port}")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
