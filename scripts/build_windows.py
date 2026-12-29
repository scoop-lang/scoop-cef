"""Build a sandboxed CEF application for x86-64 Windows."""

from __future__ import annotations

import os
import shutil
import subprocess
import uuid
from pathlib import Path

from sdk import APPS, OUT, ROOT, run

TARGET = "x86_64-pc-windows-msvc-ucrt"
# DeriveCapabilitySidsFromName(L"lpacChromeInstallFiles"), used by Chromium's
# sandbox/policy/win/sandbox_win.cc for its AppContainer processes.
LPAC_CHROME_INSTALL_FILES = (
    "S-1-15-3-1024-2302894289-466761758-1166120688-1039016420-"
    "2430351297-4240214049-4028510897-3317428798"
)


def cmake_path() -> Path:
    # A MinGW CMake earlier in PATH may default to Ninja, which rejects -A x64.
    finder = (
        Path(os.environ["ProgramFiles(x86)"])
        / "Microsoft Visual Studio/Installer/vswhere.exe"
    )
    location = "Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe"
    if finder.is_file():
        result = subprocess.check_output(
            [
                finder,
                "-latest",
                "-products",
                "*",
                "-requires",
                "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                "-find",
                location,
                "-utf8",
            ],
            encoding="utf-8",
        ).strip()
        if result:
            return Path(result)
    cmake = shutil.which("cmake.exe")
    if cmake:
        return Path(cmake)
    raise SystemExit("Install CMake and Visual Studio C++ Build Tools for x64")


def scoop_include() -> Path:
    if os.getenv("SCOOP_SYSROOT"):
        root = Path(os.environ["SCOOP_SYSROOT"])
    else:
        output = subprocess.check_output(
            ["scoopup", "show"], encoding="utf-8", cwd=ROOT
        )
        root = Path(
            next(line[6:] for line in output.splitlines() if line.startswith("Root: "))
        )
    include = root / "share/scoop/include"
    if not (include / "scoop_app.h").is_file():
        raise SystemExit(f"Missing Scoop native-app header in {include}")
    return include


def build_native(sdk: Path, deferred: bool, *, frame_test: bool = False) -> Path:
    cmake = cmake_path()
    native = OUT / ("native-deferred" if deferred else "native")
    run(
        cmake,
        "-S",
        "native/windows",
        "-B",
        native / "cmake",
        "-A",
        "x64",
        f"-DCEF_ROOT:PATH={sdk}",
        f"-DSCOOP_INCLUDE:PATH={scoop_include()}",
        f"-DCMAKE_ARCHIVE_OUTPUT_DIRECTORY_RELEASE:PATH={native}",
        f"-DCMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE:PATH={native}",
        "-DPROJECT_ARCH=x86_64",
        "-DUSE_SANDBOX=ON",
        "-DUSE_ATL=OFF",
        f"-DSC_CEF_DEFERRED={'ON' if deferred else 'OFF'}",
        f"-DSC_CEF_FRAME_TEST={'ON' if frame_test else 'OFF'}",
        "-Uapi_version" if deferred else "-Dapi_version=15800",
    )
    run(
        cmake,
        "--build",
        native / "cmake",
        "--config",
        "Release",
        "--parallel",
        6,
        "--target",
        "cef_frame_test" if frame_test else "cef_host",
    )
    return native


def hosted_example(kind: str) -> Path:
    # Keep relative dependency paths unchanged. The Windows bootstrap calls
    # appInit in a DLL instead of starting a standalone Scoop main executable.
    source = ROOT / "examples" / kind
    hosted = OUT / f"hosted-{kind}"
    hosted.mkdir(exist_ok=True)
    manifest = (source / "Cone.toml").read_text(encoding="utf-8")
    (hosted / "Cone.toml").write_text(
        manifest.replace('kind = "executable"', 'kind = "native-app"'), encoding="utf-8"
    )
    for directory in ("src", "platform"):
        if (hosted / directory).exists():
            shutil.rmtree(hosted / directory)
        if (source / directory).is_dir():
            shutil.copytree(source / directory, hosted / directory)
    entry = (ROOT / "native/windows/entry.scoop").read_text(encoding="utf-8")
    package = (source / "src/main.scoop").read_text(encoding="utf-8").splitlines()[0]
    (hosted / "src/entry.scoop").write_text(
        entry.replace("package scoop.cef.examples", package), encoding="utf-8"
    )
    return hosted


def bundle(sdk: Path, native: Path, kind: str, offline: bool) -> None:
    name = APPS[kind]
    destination = OUT / name
    # Windows TemporaryDirectory uses an owner-only ACL on Python 3.13+.
    # A renamed bundle would retain it when built by a different identity.
    # Inherit the output directory's permissions for the whole staged tree.
    staging = OUT / f"{name}-{uuid.uuid4().hex}"
    staging.mkdir()
    try:
        app = staging / name
        app.mkdir()
        binary = staging / "scoop_app.dll"
        run(
            "sco.exe",
            "build",
            hosted_example(kind),
            "--release",
            "--target",
            TARGET,
            "--target-dir",
            ROOT / "target",
            *(["--offline"] if offline else []),
            "--library-path",
            native,
            "-o",
            binary,
        )
        binary.rename(app / binary.name)
        shutil.copytree(sdk / "Resources", app, dirs_exist_ok=True)
        for file in (sdk / "Release").iterdir():
            if file.suffix in (".dll", ".bin", ".json"):
                shutil.copy2(file, app)
        shutil.copy2(sdk / "Release/bootstrapc.exe", app / f"{name}.exe")
        shutil.copy2(native / "cef_host.dll", app / f"{name}.dll")
        shutil.copy2(native / "scoop_cef.dll", app)
        for file in ("LICENSE.txt", "CREDITS.html"):
            shutil.copy2(sdk / file, app / ("CEF-" + file))
        # A private profile directory may not grant Chromium's low-privilege
        # subprocesses access. Scope read/execute to the new bundle alone.
        run("icacls.exe", app, "/grant", f"*{LPAC_CHROME_INSTALL_FILES}:(OI)(CI)(RX)")
        if destination.exists():
            shutil.rmtree(destination)
        app.rename(destination)
    finally:
        shutil.rmtree(staging)
    print(destination / f"{name}.exe")
