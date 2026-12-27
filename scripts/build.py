#!/usr/bin/env python3
"""Build the CEF bridge, helpers and Scoop applications for this host."""

from __future__ import annotations

import argparse
import os
from pathlib import Path

from sdk import APPS, host_platform, sdk_path


def build(target: str, sdk: Path, deferred: bool, offline: bool) -> None:
    host = host_platform()
    if host == "macosarm64":
        import build_macos as backend
    elif host == "windows64":
        import build_windows as backend
    else:
        import build_linux as backend
    native = backend.build_native(sdk, deferred)
    for kind in APPS:
        if target in ("all", kind):
            backend.bundle(sdk, native, kind, offline)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "target", choices=[*APPS, "all", "native"], nargs="?", default="all"
    )
    parser.add_argument("--sdk", type=Path, default=os.getenv("CEF_ROOT"))
    parser.add_argument("--require-deferred", action="store_true")
    parser.add_argument(
        "--offline", action="store_true", help="Use cached SDK and Scoop dependencies"
    )
    args = parser.parse_args()
    sdk, deferred = sdk_path(
        host_platform(), args.sdk, args.offline, args.require_deferred
    )
    build(args.target, sdk, deferred, args.offline)


if __name__ == "__main__":
    main()
