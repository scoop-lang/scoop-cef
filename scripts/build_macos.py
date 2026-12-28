"""Build the Metal bridge and self-contained macOS application bundles."""

from __future__ import annotations

import hashlib
import plistlib
import shutil
import tempfile
from pathlib import Path

from sdk import APPS, FRAMEWORK, OUT, run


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
        "-Inative",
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
    run(*cc, "native/darwin/helper.cc", *libs, "-o", native / "helper")
    run(
        *cc,
        "-dynamiclib",
        "-install_name",
        "@rpath/libscoop_cef.dylib",
        "native/page.cpp",
        "native/input.cpp",
        "native/context_menu.cpp",
        "native/surface.cpp",
        "native/darwin/surface.mm",
        "-x",
        "objective-c++",
        "native/runtime.cpp",
        "-x",
        "none",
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
        resources = contents / "Resources"
        resources.mkdir()
        shutil.copy2(sdk / "LICENSE.txt", resources / "CEF-LICENSE.txt")
        shutil.copy2(sdk / "CREDITS.html", resources / "CEF-CREDITS.html")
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
        binary.rename(contents / "MacOS" / name)
        # Sign nested code first so each enclosing bundle seals the final
        # signatures and resources, including the bridge and CEF helpers.
        framework = frameworks / FRAMEWORK
        for item in (
            *(framework / "Libraries").glob("*.dylib"),
            framework,
            frameworks / "libscoop_cef.dylib",
            *frameworks.glob("*.app"),
            contents.parent,
        ):
            run("codesign", "--force", "--sign", "-", item)
        run("codesign", "--verify", "--deep", "--strict", contents.parent)
        if app.exists():
            shutil.rmtree(app)
        contents.parent.rename(app)
    print(app / "Contents/MacOS" / name)
