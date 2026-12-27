#!/usr/bin/env python3
"""Build a macOS CEF bridge, sandbox helpers and Scoop applications."""

from __future__ import annotations

import argparse
import hashlib
import os
import platform
import plistlib
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from urllib.parse import quote

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / ".build"
VERSION = "158.0.7+g8900448+chromium-158.0.8127.108"
ARCHIVE = f"cef_binary_{VERSION}_macosarm64_minimal.tar.bz2"
SHA256 = "45a375d112040bd5b1aa38df1dedb6152b5bc44fd5cf5ee5fca85a3050aa7647"
FRAMEWORK = "Chromium Embedded Framework.framework"
APPS = {"headless": "cef-headless", "browser": "cef-browser"}


def run(*args: object) -> None:
    subprocess.run([str(arg) for arg in args], cwd=ROOT, check=True)


def default_sdk() -> Path:
    sdk = OUT / "cef"
    if sdk.is_dir():
        return sdk
    with tempfile.TemporaryDirectory(dir=OUT) as staging:
        archive = Path(staging) / ARCHIVE
        url = "https://cef-builds.spotifycdn.com/" + quote(ARCHIVE)
        run("curl", "-fL", "--retry", 3, url, "-o", archive)
        digest = hashlib.sha256()
        with archive.open("rb") as source:
            for chunk in iter(lambda: source.read(1024 * 1024), b""):
                digest.update(chunk)
        if digest.hexdigest() != SHA256:
            raise SystemExit("Unexpected CEF archive digest")
        source_dir = Path(staging) / "cef"
        source_dir.mkdir()
        run("tar", "-xf", archive, "-C", source_dir, "--strip-components=1")
        source_dir.rename(sdk)
    return sdk


def check_sdk(sdk: Path) -> bool:
    version = (sdk / "include/cef_version.h").read_text()
    if not (sdk / "Release" / FRAMEWORK).is_dir():
        raise SystemExit(f"Missing Release/{FRAMEWORK} in {sdk}")
    cpp = (
        "OnAcceleratedPaintWithFrame"
        in (sdk / "include/cef_render_handler.h").read_text()
    )
    capi = (
        "on_accelerated_paint_with_frame"
        in (sdk / "include/capi/cef_render_handler_capi.h").read_text()
    )
    wrapper = (
        "OnAcceleratedPaintWithFrame"
        in (sdk / "libcef_dll/cpptoc/render_handler_cpptoc.cc").read_text()
    )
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
        raise SystemExit(f"Expected macOS ARM64 CEF SDK {VERSION}")
    return cpp


def build_native(sdk: Path, deferred: bool) -> Path:
    default = sdk == OUT / "cef"
    build = OUT / (
        "wrapper"
        if default
        else "wrapper-" + hashlib.sha256(str(sdk).encode()).hexdigest()[:12]
    )
    # Omit api_version for the experimental API. CEF CMake only accepts
    # five-digit released versions for an explicit api_version.
    config = ["-Uapi_version"] if deferred else ["-Dapi_version=15800"]
    run(
        "cmake",
        "-G",
        "Ninja",
        "-S",
        sdk,
        "-B",
        build,
        "-DCMAKE_BUILD_TYPE=Release",
        "-DPROJECT_ARCH=arm64",
        "-DUSE_SANDBOX=ON",
        *config,
    )
    run("cmake", "--build", build, "--target", "libcef_dll_wrapper", "--parallel", 8)
    native = OUT / ("native-deferred" if deferred else "native")
    native.mkdir(exist_ok=True)
    api = "-DSC_CEF_DEFERRED" if deferred else "-DCEF_API_VERSION=15800"
    cc = [
        "xcrun",
        "clang++",
        "-std=c++20",
        "-O2",
        "-fobjc-arc",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-Wno-unused-parameter",
        "-Wno-missing-field-initializers",
        "-fno-exceptions",
        "-fno-rtti",
        "-DNDEBUG",
        api,
        "-mmacosx-version-min=13.0",
        "-I",
        sdk,
    ]
    libs = [
        build / "libcef_dll_wrapper/libcef_dll_wrapper.a",
        "-framework",
        "Metal",
        "-framework",
        "Cocoa",
        "-framework",
        "IOSurface",
        "-Wl,-dead_strip",
    ]
    run(*cc, "native/helper.cc", *libs, "-o", native / "helper")
    run(
        *cc,
        "-dynamiclib",
        "-install_name",
        "@rpath/libscoop_cef.dylib",
        "native/page.cpp",
        "native/input.cpp",
        "native/runtime.mm",
        "native/surface.mm",
        *libs,
        "-o",
        native / "libscoop_cef.dylib",
    )
    return native


def plist(contents: Path, name: str, identifier: str, background: bool) -> None:
    values = {
        "CFBundleName": name,
        "CFBundleExecutable": name,
        "CFBundleIdentifier": identifier,
        "CFBundlePackageType": "APPL",
        "CFBundleVersion": "1",
        "CFBundleShortVersionString": "0.1.0",
        "LSMinimumSystemVersion": "13.0",
        "NSHighResolutionCapable": True,
        "LSUIElement": background,
    }
    (contents / "Info.plist").write_bytes(plistlib.dumps(values))


def bundle(sdk: Path, native: Path, kind: str, offline: bool) -> None:
    name = APPS[kind]
    identifier = "org.scoop-lang.cef." + kind
    app = OUT / (name + ".app")
    with tempfile.TemporaryDirectory(dir=OUT) as staging:
        contents = Path(staging) / app.name / "Contents"
        binary = Path(staging) / name
        (contents / "MacOS").mkdir(parents=True)
        frameworks = contents / "Frameworks"
        frameworks.mkdir()
        # Chromium treats LSUIElement as a nested Helper bundle and resolves
        # its framework three directories up. The CLI hides via AppKit instead.
        plist(contents, name, identifier, False)
        run("ditto", sdk / "Release" / FRAMEWORK, frameworks / FRAMEWORK)
        shutil.copy2(native / "libscoop_cef.dylib", frameworks)
        shutil.copy2(sdk / "LICENSE.txt", contents / "CEF-LICENSE.txt")
        shutil.copy2(sdk / "CREDITS.html", contents / "CEF-CREDITS.html")
        for role in ("", "Alerts", "GPU", "Plugin", "Renderer"):
            helper = name + " Helper" + (f" ({role})" if role else "")
            suffix = ".helper" + ("." + role if role else "")
            sub = frameworks / (helper + ".app") / "Contents"
            (sub / "MacOS").mkdir(parents=True)
            plist(sub, helper, identifier + suffix, True)
            shutil.copy2(native / "helper", sub / "MacOS" / helper)
        flags = ["--offline"] if offline else []
        run(
            "scoop",
            "build",
            f"examples/{kind}",
            "--release",
            *flags,
            "--library-path",
            frameworks,
            "-o",
            binary,
        )
        # Scoop records --library-path as an absolute LC_RPATH. Use the
        # bundled library even when the app is moved to another directory.
        run(
            "xcrun",
            "install_name_tool",
            "-rpath",
            frameworks,
            "@executable_path/../Frameworks",
            binary,
        )
        run("codesign", "--force", "--sign", "-", binary)
        binary.rename(contents / "MacOS" / name)
        if app.exists():
            shutil.rmtree(app)
        contents.parent.rename(app)
    print(app / "Contents/MacOS" / name)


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
    if (sys.platform, platform.machine()) != ("darwin", "arm64"):
        parser.error("This build currently targets Apple silicon on macOS")
    OUT.mkdir(exist_ok=True)
    patched = OUT / "cef-deferred_minimal"
    if not args.sdk and patched.is_dir():
        args.sdk = patched
    if args.require_deferred and not args.sdk:
        parser.error("Build the patched CEF SDK or select it with --sdk or CEF_ROOT")
    if args.offline and not args.sdk and not (OUT / "cef").is_dir():
        parser.error("No local CEF SDK. Supply --sdk or run once without --offline")
    sdk = args.sdk.resolve() if args.sdk else default_sdk()
    deferred = check_sdk(sdk)
    if args.require_deferred and not deferred:
        parser.error("A patched CEF SDK with OnAcceleratedPaintWithFrame is required")
    print(
        sdk,
        "CEF rendering:",
        "deferred shared frame" if deferred else "stock Metal copy",
        flush=True,
    )
    native = build_native(sdk, deferred)
    for kind in APPS:
        if args.target in ("all", kind):
            bundle(sdk, native, kind, args.offline)


if __name__ == "__main__":
    main()
