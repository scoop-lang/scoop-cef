"""Select one complete CEF SDK for both the bridge and the helper."""

from __future__ import annotations

import hashlib
import platform as system
import subprocess
import sys
import tempfile
from pathlib import Path
from urllib.parse import quote

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / ".build"
VERSION = "158.0.7+g8900448+chromium-158.0.8127.108"
DEFERRED_TAG = "v158.0.7-scoop.1"
DEFERRED_SDK = OUT / f"cef-deferred-{DEFERRED_TAG}"
DEFERRED_SHA256 = {
    "macosarm64": "21f3aa7bdde766b43ac82a00fd7c87f75a70639a16e49b4afaad2170626130e2",
    "linux64": "ecbb05c29aa395ddaf60cdcb589e52c1e1e5e7e018ae1a4cc5b005a5eeb29999",
    "windows64": "a8d35e5e42f6a87db4c8a9e5f49170d9f3a241ac68ffdf8d7452375f9157f47d",
}
SHA256 = {
    "macosarm64": "45a375d112040bd5b1aa38df1dedb6152b5bc44fd5cf5ee5fca85a3050aa7647",
    "linux64": "c3000d1c405d083ecc8607908a1c211a1ea069c208a129de32d1fdf462381085",
    "windows64": "023833365c59078555fc083642083dfdd047213bc91f2fbf54074089bfc3e9af",
}
FRAMEWORK = "Chromium Embedded Framework.framework"
APPS = {"headless": "cef-headless", "browser": "cef-browser"}


def host_platform() -> str:
    arch = system.machine().lower()
    if sys.platform == "darwin" and arch == "arm64":
        return "macosarm64"
    if arch in ("amd64", "x86_64"):
        if sys.platform == "linux":
            return "linux64"
        if sys.platform == "win32":
            return "windows64"
    raise SystemExit(f"Unsupported CEF host: {sys.platform} {arch}")


def run(*args: object) -> None:
    subprocess.run([str(arg) for arg in args], cwd=ROOT, check=True)


def default_sdk(platform: str, deferred: bool, offline: bool) -> Path:
    sdk = DEFERRED_SDK if deferred else OUT / "cef"
    if sdk.is_dir():
        return sdk
    if offline:
        raise SystemExit("No local CEF SDK. Supply --sdk or run once without --offline")
    if deferred:
        chromium = VERSION.split("+chromium-")[1]
        name = f"scoop-cef-{DEFERRED_TAG}-chromium-{chromium}-{platform}.tar.gz"
        url = f"https://github.com/scoop-lang/scoop-cef-support/releases/download/{DEFERRED_TAG}/{name}"
        expected = DEFERRED_SHA256[platform]
    else:
        name = f"cef_binary_{VERSION}_{platform}_minimal.tar.bz2"
        url = "https://cef-builds.spotifycdn.com/" + quote(name)
        expected = SHA256[platform]
    with tempfile.TemporaryDirectory(dir=OUT) as staging:
        archive = Path(staging) / name
        run("curl", "-fL", "--retry", 3, url, "-o", archive)
        digest = hashlib.sha256()
        with archive.open("rb") as source:
            for chunk in iter(lambda: source.read(1024 * 1024), b""):
                digest.update(chunk)
        if digest.hexdigest() != expected:
            raise SystemExit("Unexpected CEF archive digest")
        source_dir = Path(staging) / "cef"
        source_dir.mkdir()
        run("tar", "-xf", archive, "-C", source_dir, "--strip-components=1")
        source_dir.rename(sdk)
    return sdk


def check_sdk(sdk: Path, platform: str) -> bool:
    version = (sdk / "include/cef_version.h").read_text(encoding="utf-8")
    library = {
        "macosarm64": FRAMEWORK,
        "linux64": "libcef.so",
        "windows64": "libcef.dll",
    }[platform]
    if not (sdk / "Release" / library).exists():
        raise SystemExit(f"Missing Release/{library} in {sdk}")
    if platform == "windows64" and not (sdk / "Release/bootstrapc.exe").is_file():
        raise SystemExit("The CEF Windows SDK must include Release/bootstrapc.exe")
    cpp = "OnAcceleratedPaintWithFrame" in (
        sdk / "include/cef_render_handler.h"
    ).read_text(encoding="utf-8")
    capi = "on_accelerated_paint_with_frame" in (
        sdk / "include/capi/cef_render_handler_capi.h"
    ).read_text(encoding="utf-8")
    wrapper = "OnAcceleratedPaintWithFrame" in (
        sdk / "libcef_dll/cpptoc/render_handler_cpptoc.cc"
    ).read_text(encoding="utf-8")
    if cpp != capi or cpp != wrapper:
        raise SystemExit(
            "The deferred frame SDK must include the regenerated C API and wrapper"
        )
    # A new commit in a patched checkout changes the CEF version suffix.
    if cpp:
        expected = (
            "#define CEF_VERSION_MAJOR 158",
            "#define CHROME_VERSION_MAJOR 158",
            "#define CHROME_VERSION_MINOR 0",
            "#define CHROME_VERSION_BUILD 8127",
            "#define CHROME_VERSION_PATCH 108",
        )
        if not all(macro in version.splitlines() for macro in expected):
            raise SystemExit("Expected CEF 158 with Chromium 158.0.8127.108")
    elif VERSION not in version:
        raise SystemExit(f"Expected {platform} CEF SDK {VERSION}")
    return cpp


def sdk_path(
    platform: str, sdk: Path | None, offline: bool, require_deferred: bool
) -> tuple[Path, bool]:
    OUT.mkdir(exist_ok=True)
    if not sdk:
        support = ROOT.parent / "scoop-cef-support" / ".build" / platform
        for candidate in (support / "cef-deferred_minimal", DEFERRED_SDK):
            if candidate.is_dir():
                sdk = candidate
                break
    sdk = sdk.resolve() if sdk else default_sdk(platform, require_deferred, offline)
    deferred = check_sdk(sdk, platform)
    if require_deferred and not deferred:
        raise SystemExit(
            "A patched CEF SDK with OnAcceleratedPaintWithFrame is required"
        )
    print(sdk, "deferred SDK" if deferred else "stock SDK", flush=True)
    return sdk, deferred
