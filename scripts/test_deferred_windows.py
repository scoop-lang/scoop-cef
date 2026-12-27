#!/usr/bin/env python3
"""Exercise the D3D11 shared texture producer and D3D12 frame lifetime."""

import argparse
import os
import subprocess
import tempfile
from pathlib import Path

from build_windows import TARGET, build_native
from sdk import OUT, run, sdk_path


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, default=os.getenv("CEF_ROOT"))
    parser.add_argument("--offline", action="store_true")
    args = parser.parse_args()
    sdk, deferred = sdk_path("windows64", args.sdk, args.offline, True)
    native = build_native(sdk, deferred, frame_test=True)
    with tempfile.TemporaryDirectory(dir=OUT) as staging:
        test = Path(staging) / "deferred.exe"
        run(
            "sco.exe",
            "build",
            "tests/deferred",
            "--release",
            "--target",
            TARGET,
            "--library-path",
            native,
            "-o",
            test,
            *(["--offline"] if args.offline else []),
        )
        env = dict(os.environ, PATH=str(native) + os.pathsep + os.environ["PATH"])
        subprocess.run([test], env=env, check=True, timeout=60)


if __name__ == "__main__":
    main()
