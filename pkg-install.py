#!/usr/bin/env python3
"""Install pkg files on the PS5 straight from this PC, using ethftp."""

from __future__ import annotations

import argparse
import ftplib
import re
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import quote

MAGICS = (b"\x7fCNT", b"\x7fFIH")  # PS4 and PS5 pkgs
START_TIMEOUT = 60  # seconds for the console to make its first request
QUIET_TIME = 15  # seconds without traffic before a resumed download counts as over


def parse_range(header: str | None, size: int) -> tuple[int, int] | None:
    """Return (start, end) with end exclusive, or None if it can't be served."""
    match = re.fullmatch(r"bytes=(\d*)-(\d*)", (header or "").strip())
    if not match or not any(match.groups()):
        return 0, size
    first, last = match.groups()
    if not first:
        start, end = max(size - int(last), 0), size
    else:
        start, end = int(first), min(int(last) + 1, size) if last else size
    return (start, end) if start < end else None


class Server(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, addr: tuple[str, int], verbose: bool) -> None:
        super().__init__(addr, Handler)
        self.verbose = verbose
        self.lock = threading.Lock()
        self.file: Path | None = None
        self.path = ""
        self.sent = 0
        self.last_sent = 0.0

    def offer(self, index: int, file: Path) -> str:
        """Serve this file from now on, and return its URL."""
        with self.lock:
            self.file = file
            self.path = f"/{index}/{quote(file.name)}"
            self.sent = 0
        host, port = self.server_address[:2]
        return f"http://{host}:{port}{self.path}"

    def handle_error(self, request, client_address) -> None:
        # Dropped connections are normal: the console stops reading when it likes.
        if not isinstance(sys.exc_info()[1], (ConnectionError, TimeoutError)):
            super().handle_error(request, client_address)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server: Server

    def do_HEAD(self) -> None:
        self.reply(send_body=False)

    def do_GET(self) -> None:
        self.reply(send_body=True)

    def reply(self, send_body: bool) -> None:
        # The console adds its own query string to the URL.
        if self.path.partition("?")[0] != self.server.path:
            self.send_error(404)
            return

        with self.server.file.open("rb") as file:
            size = self.server.file.stat().st_size
            span = parse_range(self.headers["Range"], size)
            if not span:
                self.send_response(416)
                self.send_header("Content-Range", f"bytes */{size}")
                self.send_header("Content-Length", "0")
                self.end_headers()
                return

            start, end = span
            partial = span != (0, size)
            self.send_response(206 if partial else 200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("Content-Length", str(end - start))
            if partial:
                self.send_header("Content-Range", f"bytes {start}-{end - 1}/{size}")
            self.end_headers()
            if send_body:
                self.send_file(file, start, end)

    def send_file(self, file, start: int, end: int) -> None:
        try:
            self.connection.sendfile(file, start, end - start)
        finally:
            # sendfile leaves the file at the last byte sent, even when it fails.
            with self.server.lock:
                self.server.sent += file.tell() - start
                self.server.last_sent = time.monotonic()

    def log_message(self, format: str, *args) -> None:
        if self.server.verbose:
            super().log_message(format, *args)


def install(ftp: ftplib.FTP, server: Server, index: int, file: Path) -> None:
    url = server.offer(index, file)
    size = file.stat().st_size
    started = time.monotonic()
    content_id = ftp.sendcmd(f"SITE PKGINST {url} {file.stem}")[4:].strip()
    print(f"{file.name}: {content_id}")

    while True:
        try:
            reply = ftp.sendcmd(f"SITE PKGSTAT {content_id}")
        except ftplib.error_perm as e:
            # There may be no status yet right after the install starts.
            if time.monotonic() - started > START_TIMEOUT:
                raise RuntimeError(f"the console lost track of it: {e}") from None
            time.sleep(1)
            continue

        status, done, total, error = reply[4:].rsplit(" ", 3)
        done, total = int(done), int(total)
        if int(error, 16):
            raise RuntimeError(f"the console reported error {error}")

        percent = 100 * done / total if total else 0
        print(f"\r  {status:<14}{percent:5.1f}%", end="", flush=True)

        # An installed title already reads as playable while its update is still
        # downloading, so check what this PC has sent as well.
        now = time.monotonic()
        with server.lock:
            sent, quiet = server.sent, now - server.last_sent
        if status == "playable" and done >= total:
            if sent >= size or (sent and quiet > QUIET_TIME):
                print("\n  installed")
                return
        if not sent and now - started > START_TIMEOUT:
            raise RuntimeError(
                "the console never read the file; check that this PC's firewall "
                f"allows TCP port {server.server_address[1]} from the PS5"
            )
        time.sleep(1)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pkg", nargs="+", type=Path)
    parser.add_argument("--ps5", default="10.55.0.2:2122", metavar="IP:PORT")
    parser.add_argument("--port", type=int, default=8123, help="port to use on this PC")
    parser.add_argument("-v", "--verbose", action="store_true", help="log requests")
    args = parser.parse_args()

    for file in args.pkg:
        try:
            with file.open("rb") as f:
                if f.read(4) not in MAGICS:
                    parser.error(f"{file} is not a pkg file")
        except OSError as e:
            parser.error(f"cannot read {file}: {e.strerror}")

    host, _, ftp_port = args.ps5.partition(":")
    failed = 0
    try:
        with ftplib.FTP() as ftp:
            ftp.connect(host, int(ftp_port or 2122), timeout=30)
            # Listen only on the address that faces the PS5.
            with Server((ftp.sock.getsockname()[0], args.port), args.verbose) as server:
                threading.Thread(target=server.serve_forever, daemon=True).start()
                for index, file in enumerate(args.pkg):
                    try:
                        install(ftp, server, index, file)
                    except (ftplib.Error, RuntimeError) as e:
                        print(f"\n  {file.name} failed: {e}", file=sys.stderr)
                        failed += 1
    except (OSError, EOFError) as e:
        print(f"\nconnection problem: {e}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("\nstopped; the console cannot finish without this PC", file=sys.stderr)
        return 1
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
