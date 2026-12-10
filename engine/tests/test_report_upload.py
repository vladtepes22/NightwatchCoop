#!/usr/bin/env python3
"""scripts/report_upload.py against scripts/report_receiver.py on this machine. python tests/test_report_upload.py"""
import io
import sys
import tempfile
import threading
import unittest
import urllib.error
import urllib.request
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
import report_receiver  # noqa: E402
import report_upload  # noqa: E402


class ReportUploadTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.server = report_receiver.make_server(self.root / "in", port=0)
        self.url = f"http://127.0.0.1:{self.server.server_address[1]}/report"
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        buffer = io.BytesIO()
        with zipfile.ZipFile(buffer, "w") as z:
            z.writestr("info.txt", "test")
        self.zip = self.root / "bundle.zip"
        self.zip.write_bytes(buffer.getvalue())

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.tmp.cleanup()

    def stored(self):
        return sorted((self.root / "in").glob("*.zip"))

    def test_round_trip(self):
        name = report_upload.upload(self.url, self.zip)
        self.assertEqual([p.stem for p in self.stored()], [name])
        self.assertEqual(self.stored()[0].read_bytes(), self.zip.read_bytes())

    def test_only_https_or_this_machine(self):
        for url in ("", "http://example.com/r", "ftp://example.com/r", "https://user:pw@example.com/r", "example.com"):
            with self.assertRaises(ValueError):
                report_upload.check_url(url)
        self.assertEqual(report_upload.check_url("https://example.com/r"), "https://example.com/r")

    def test_not_a_zip_is_not_sent_or_stored(self):
        bad = self.root / "bad.zip"
        bad.write_bytes(b"hello")
        with self.assertRaises(ValueError):
            report_upload.upload(self.url, bad)
        with self.assertRaises(urllib.error.HTTPError) as raised:
            urllib.request.urlopen(urllib.request.Request(self.url, data=b"hello", method="POST"), timeout=10)
        self.assertEqual(raised.exception.code, 400)
        self.assertEqual(self.stored(), [])

    def test_limits(self):
        for _ in range(report_receiver.PER_HOUR):
            report_upload.upload(self.url, self.zip)
        with self.assertRaises(urllib.error.HTTPError) as raised:
            report_upload.upload(self.url, self.zip)
        self.assertEqual(raised.exception.code, 429)
        self.assertEqual(len(self.stored()), report_receiver.PER_HOUR)

    def test_untrusted_zip_shapes_are_refused(self):
        def zipped(name, data=b"x"):
            buffer = io.BytesIO()
            with zipfile.ZipFile(buffer, "w") as z:
                z.writestr(name, data)
            return buffer.getvalue()
        self.assertIsNone(report_receiver.zip_problem(zipped("logs/run.log")))
        for name in ("../evil.txt", "/abs.txt", "a/../../evil.txt", "C:/evil.txt"):
            self.assertEqual(report_receiver.zip_problem(zipped(name)), "unsafe name", name)
        self.assertEqual(report_receiver.zip_problem(b"PK\x03\x04 truncated"), "not a zip")
        bad = self.root / "unsafe.zip"
        bad.write_bytes(zipped("../evil.txt"))
        with self.assertRaises(urllib.error.HTTPError) as raised:
            report_upload.upload(self.url, bad)
        self.assertEqual(raised.exception.code, 400)
        self.assertEqual(self.stored(), [])

    def test_forwarded_for_only_from_a_trusted_proxy(self):
        of = report_receiver.sender_of
        self.assertEqual(of("127.0.0.1", "203.0.113.5", set()), "127.0.0.1")  # not configured: ignored
        self.assertEqual(of("198.51.100.9", "203.0.113.5", {"127.0.0.1"}), "198.51.100.9")  # not from a proxy
        self.assertEqual(of("127.0.0.1", "203.0.113.5", {"127.0.0.1"}), "203.0.113.5")
        self.assertEqual(of("127.0.0.1", "1.2.3.4, 203.0.113.5", {"127.0.0.1"}), "203.0.113.5")  # the proxy's own entry
        self.assertEqual(of("127.0.0.1", "203.0.113.5, 127.0.0.1", {"127.0.0.1"}), "203.0.113.5")
        self.assertEqual(of("127.0.0.1", "not an address", {"127.0.0.1"}), "127.0.0.1")
        self.assertEqual(of("127.0.0.1", "", {"127.0.0.1"}), "127.0.0.1")

    def test_per_sender_limit_follows_the_forwarded_address(self):
        proxied = report_receiver.make_server(self.root / "p", port=0, trusted_proxies=["127.0.0.1"])
        threading.Thread(target=proxied.serve_forever, daemon=True).start()
        url = f"http://127.0.0.1:{proxied.server_address[1]}/"
        try:
            def post(addr):
                request = urllib.request.Request(url, data=self.zip.read_bytes(), method="POST",
                                                 headers={"X-Forwarded-For": addr})
                return urllib.request.urlopen(request, timeout=10).status
            for _ in range(report_receiver.PER_HOUR):
                self.assertEqual(post("203.0.113.5"), 200)
            with self.assertRaises(urllib.error.HTTPError) as raised:
                post("203.0.113.5")
            self.assertEqual(raised.exception.code, 429)
            self.assertEqual(post("203.0.113.6"), 200)  # another sender behind the same proxy is not limited
        finally:
            proxied.shutdown()
            proxied.server_close()

    def test_full_and_get(self):
        small = report_receiver.make_server(self.root / "small", port=0, max_total=10)
        threading.Thread(target=small.serve_forever, daemon=True).start()
        try:
            with self.assertRaises(urllib.error.HTTPError) as raised:
                report_upload.upload(f"http://127.0.0.1:{small.server_address[1]}/", self.zip)
            self.assertEqual(raised.exception.code, 507)
        finally:
            small.shutdown()
            small.server_close()
        with self.assertRaises(urllib.error.HTTPError) as raised:
            urllib.request.urlopen(self.url, timeout=10)
        self.assertEqual(raised.exception.code, 404)

    def test_refusal_with_a_large_body_is_still_an_answer(self):
        """A 507 sent with the body unread was reset by Windows (ConnectionAbortedError) now and then."""
        buffer = io.BytesIO()
        with zipfile.ZipFile(buffer, "w") as z:
            z.writestr("big.bin", b"x" * 300000)
        big = self.root / "big.zip"
        big.write_bytes(buffer.getvalue())
        small = report_receiver.make_server(self.root / "small", port=0, max_total=10)
        threading.Thread(target=small.serve_forever, daemon=True).start()
        try:
            for _ in range(15):
                with self.assertRaises(urllib.error.HTTPError) as raised:
                    report_upload.upload(f"http://127.0.0.1:{small.server_address[1]}/", big)
                self.assertEqual(raised.exception.code, 507)
        finally:
            small.shutdown()
            small.server_close()


if __name__ == "__main__":
    unittest.main()
