#!/usr/bin/env python3
"""Build and exercise the real CEF bundles, including the GPU and CPU UI paths."""

from __future__ import annotations

import argparse
import os
import struct
import subprocess
import sys
import tempfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from threading import Thread

from build import build
from sdk import APPS, OUT, ROOT, host_platform, sdk_path


class BlankPage(BaseHTTPRequestHandler):
    def do_GET(self) -> None:
        if self.path == "/?redirect":
            self.send_response(302)
            self.send_header("Location", "/?final")
            self.end_headers()
            return
        if self.path == "/?stall":
            # Keep the request pending until the browser stops it or navigates away.
            self.connection.settimeout(8)
            try:
                self.connection.recv(1)
            except (TimeoutError, ConnectionResetError):
                pass
            return
        if self.path == "/?no-content":
            self.send_response(204)
            self.end_headers()
            return
        body = b"<!doctype html><meta charset=utf-8><body data-scoop-navigation></body>"
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, message: str, *args: object) -> None:
        pass


def contents(kind: str) -> Path:
    return OUT / (APPS[kind] + ".app") / "Contents"


def binary(kind: str) -> Path:
    name = APPS[kind]
    if sys.platform == "darwin":
        return contents(kind) / "MacOS" / name
    return OUT / name / (name + (".exe" if sys.platform == "win32" else ""))


def browser(*args: str) -> None:
    if sys.platform != "darwin":
        env = dict(os.environ, SCOOP_CEF_TEST="1")
        if sys.platform == "linux" and "--cpu" not in args:
            env["SCOOP_RENDERER"] = "gles"
        result = subprocess.run(
            [binary("browser"), "--self-test", *args],
            env=env,
            stdout=subprocess.PIPE,
            timeout=90,
            check=True,
        )
        output = result.stdout.decode("utf-8", errors="replace")
        print(output, end="", flush=True)
        if "Scoop UI CEF self-test passed" not in output.splitlines():
            raise RuntimeError("CEF browser did not complete its window test")
        return
    # Launch Services brings the window to the foreground. 'open -W' itself
    # does not report the exit status, so require the post-shutdown result.
    with tempfile.TemporaryDirectory() as work:
        output = Path(work) / "stdout"
        errors = Path(work) / "stderr"
        output.touch()
        errors.touch()
        logging = (
            ["--env", "SCOOP_CEF_LOG=1"] if os.getenv("SCOOP_CEF_LOG") == "1" else []
        )
        subprocess.run(
            [
                "/usr/bin/open",
                "-n",
                "-W",
                "--env",
                "SCOOP_CEF_TEST=1",
                *logging,
                "--stdout",
                output,
                "--stderr",
                errors,
                contents("browser").parent,
                "--args",
                "--self-test",
                *args,
            ],
            timeout=90,
            check=True,
        )
        result = output.read_text()
        print(result, end="", flush=True)
        sys.stderr.write(errors.read_text(errors="replace"))
        if "Scoop UI CEF self-test passed" not in result.splitlines():
            raise RuntimeError("CEF browser did not complete its window test")


def headless() -> None:
    if sys.platform == "darwin":
        # Exercise short-lived CLI shutdown without any test-only flags.
        env = os.environ.copy()
        env.pop("SCOOP_CEF_TEST", None)
        result = subprocess.run(
            [binary("headless"), "data:text/html,<title>CLI</title>"],
            env=env,
            stdout=subprocess.PIPE,
            timeout=30,
            check=True,
        )
        if result.stdout.strip() != b'"CLI"':
            raise RuntimeError(f"Unexpected CLI output: {result.stdout!r}")
    # A real origin is necessary for testing reloads, fragment navigation and storage.
    with (
        ThreadingHTTPServer(("127.0.0.1", 0), BlankPage) as server,
        tempfile.TemporaryDirectory() as work,
    ):
        thread = Thread(target=server.serve_forever, daemon=True)
        thread.start()
        output = Path(work) / "page.png"
        try:
            subprocess.run(
                [
                    binary("headless"),
                    "--self-test-url",
                    f"http://127.0.0.1:{server.server_port}/",
                    output,
                ],
                cwd=ROOT,
                env=dict(os.environ, SCOOP_CEF_TEST="1"),
                timeout=90,
                check=True,
            )
        finally:
            server.shutdown()
            thread.join()
        with output.open("rb") as png:
            header = png.read(24)
        if header[:16] != b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR" or struct.unpack(
            ">II", header[16:]
        ) != (800, 600):
            raise RuntimeError("Expected an 800×600 PNG from the browser")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--offline", action="store_true")
    parser.add_argument("--sdk", type=Path, default=os.getenv("CEF_ROOT"))
    parser.add_argument(
        "--require-deferred",
        action="store_true",
        help="Require the deferred-frame SDK and shared frames in GPU tests",
    )
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--headless", action="store_true", help="Build only the CLI")
    mode.add_argument(
        "--no-window",
        action="store_true",
        help="Build both apps and run both Cone suites and CLI tests without opening a window",
    )
    mode.add_argument("--cpu-only", action="store_true", help="Skip GPU tests")
    args = parser.parse_args()
    flags = ["--offline"] if args.offline else []
    target = "headless" if args.headless else "all"
    env = os.environ.copy()
    sdk, patched = sdk_path(
        host_platform(), args.sdk, args.offline, args.require_deferred
    )
    build(target, sdk, patched, args.offline)
    env["CEF_ROOT"] = str(sdk)
    windows = sys.platform == "win32"
    if windows:
        env["PATH"] = str(binary("headless").parent) + os.pathsep + env["PATH"]

    for kind, cone in [("headless", "scoop.cef"), ("browser", "scoop.ui.webview")]:
        if kind == "browser" and args.headless:
            break
        lib = binary(kind).parent
        if windows:
            lib = OUT / ("native-deferred" if patched else "native")
        elif sys.platform == "darwin":
            lib = contents(kind) / "Frameworks"
        subprocess.run(
            [
                "sco.exe" if windows else "scoop",
                "test",
                cone,
                "--release",
                *flags,
                "--library-path",
                lib,
                *(["--target", "x86_64-pc-windows-msvc-ucrt"] if windows else []),
            ],
            cwd=ROOT,
            env=env,
            check=True,
        )
    headless()
    if not args.headless and not args.no_window:
        strict = ["--require-shared"] if args.require_deferred else []
        if not args.cpu_only and (sys.platform != "linux" or patched):
            browser(*strict)
        browser("--cpu")
        if patched and not args.cpu_only:
            producer = {
                "darwin": [ROOT / "scripts/test_deferred.sh", *flags],
                "linux": [ROOT / "scripts/test_linux_deferred.sh", *flags],
                "win32": [
                    sys.executable,
                    ROOT / "scripts/test_deferred_windows.py",
                    *flags,
                ],
            }
            subprocess.run(producer[sys.platform], cwd=ROOT, env=env, check=True)


if __name__ == "__main__":
    main()
