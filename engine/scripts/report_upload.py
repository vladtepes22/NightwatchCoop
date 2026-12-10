#!/usr/bin/env python3
"""Send a support bundle (scripts/support_bundle.py, secrets already removed) to a receiver.

  python scripts/report_upload.py URL BUNDLE.zip

Opt-in only: there is no default address. The launcher uses "report_upload_url" from launcher_settings.json and asks
before every send. https only (http is accepted for this machine, to try scripts/report_receiver.py).
"""
import sys
import urllib.parse
import urllib.request
from pathlib import Path

MAX_BYTES = 50 * 1024 * 1024
_LOCAL = ("127.0.0.1", "localhost", "::1")


def check_url(url):
    """The URL, or ValueError saying why nothing may be sent there."""
    url = (url or "").strip()
    parts = urllib.parse.urlsplit(url)
    if not parts.hostname:
        raise ValueError("no report address set")
    if parts.username or parts.password:
        raise ValueError("a report address must not carry a user name or password")
    if parts.scheme != "https" and not (parts.scheme == "http" and parts.hostname in _LOCAL):
        raise ValueError("the report address must start with https://")
    return url


class _NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *args, **kwargs):  # the report goes where the user agreed to, nowhere else
        return None


def upload(url, zip_path, timeout=60):
    """POSTs the zip; returns the receiver's answer (its report id, at most 200 characters)."""
    url = check_url(url)
    data = Path(zip_path).read_bytes()
    if not data.startswith(b"PK"):
        raise ValueError(f"{zip_path} is not a zip")
    if len(data) > MAX_BYTES:
        raise ValueError(f"the report is {len(data) // (1024 * 1024)} MB; the limit is {MAX_BYTES // (1024 * 1024)} MB")
    request = urllib.request.Request(url, data=data, method="POST",
                                     headers={"Content-Type": "application/zip", "User-Agent": "bbport-report"})
    with urllib.request.build_opener(_NoRedirect).open(request, timeout=timeout) as answer:
        return answer.read(200).decode("utf-8", "replace").strip()


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    try:
        print(upload(sys.argv[1], sys.argv[2]))
    except (OSError, ValueError) as ex:
        sys.exit(f"not sent: {ex}")
