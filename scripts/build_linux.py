"""Build an x86-64 Linux CEF bridge, helper and relocatable Scoop applications."""

from __future__ import annotations

import hashlib
import os
import shutil
import tempfile
from pathlib import Path

from sdk import APPS, OUT, run


def build_native(sdk: Path, deferred: bool) -> Path:
    tag = hashlib.sha256(str(sdk).encode()).hexdigest()[:12]
    build = OUT / f"linux-wrapper-{tag}"
    api = ["-Uapi_version"] if deferred else ["-Dapi_version=15800"]
    run(
        "cmake",
        "-G",
        "Ninja",
        "-S",
        sdk,
        "-B",
        build,
        "-DCMAKE_BUILD_TYPE=Release",
        "-DPROJECT_ARCH=x86_64",
        "-DCMAKE_POSITION_INDEPENDENT_CODE=ON",
        *api,
    )
    run("cmake", "--build", build, "--target", "libcef_dll_wrapper", "--parallel", 8)
    native = OUT / ("native-deferred" if deferred else "native")
    native.mkdir(exist_ok=True)
    cc = [
        os.getenv("CXX", "c++"),
        "-std=c++20",
        "-O2",
        "-fPIC",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-Wno-unused-parameter",
        "-Wno-missing-field-initializers",
        "-fno-exceptions",
        "-fno-rtti",
        "-DNDEBUG",
        "-DSC_CEF_DEFERRED" if deferred else "-DCEF_API_VERSION=15800",
        "-I",
        sdk,
        "-I",
        "native",
    ]
    libs = [
        build / "libcef_dll_wrapper/libcef_dll_wrapper.a",
        "-L",
        sdk / "Release",
        "-lcef",
        "-pthread",
        "-ldl",
        "-Wl,-rpath,$ORIGIN",
        "-Wl,-z,defs",
    ]
    run(*cc, "native/linux/helper.cc", *libs, "-o", native / "cef-helper")
    run(
        *cc,
        "-shared",
        "-Wl,-soname,libscoop_cef_impl.so",
        "-Wl,-Bsymbolic-functions",
        "native/page.cpp",
        "native/input.cpp",
        "native/context_menu.cpp",
        "native/runtime.cpp",
        "native/surface.cpp",
        "native/linux/platform.cpp",
        "native/linux/surface.cpp",
        *libs,
        "-lEGL",
        "-lGLESv2",
        "-o",
        native / "libscoop_cef_impl.so",
    )
    run(
        os.getenv("CC", "cc"),
        "-std=gnu11",
        "-O2",
        "-fPIC",
        "-shared",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-Wl,-soname,libscoop_cef.so",
        "-Wl,-z,defs",
        "-I",
        "native",
        "native/linux/loader.c",
        "-ldl",
        "-pthread",
        "-o",
        native / "libscoop_cef.so",
    )
    return native


def bundle(sdk: Path, native: Path, kind: str, offline: bool) -> None:
    name = APPS[kind]
    destination = OUT / name
    with tempfile.TemporaryDirectory(dir=OUT) as staging:
        app = Path(staging) / name
        # GTK and Skia use the system Vulkan loader. CEF's optional copy
        # must not shadow it in the application's RUNPATH.
        ignore = shutil.ignore_patterns("libvulkan.so.1") if kind == "browser" else None
        shutil.copytree(sdk / "Release", app, ignore=ignore)
        shutil.copytree(sdk / "Resources", app, dirs_exist_ok=True)
        for filename in ("cef-helper", "libscoop_cef.so", "libscoop_cef_impl.so"):
            shutil.copy2(native / filename, app)
        for filename in ("LICENSE.txt", "CREDITS.html"):
            shutil.copy2(sdk / filename, app / ("CEF-" + filename))
        flags = ["--offline"] if offline else []
        run(
            "scoop",
            "build",
            f"examples/{kind}",
            "--release",
            *flags,
            "--library-path",
            app,
            "-o",
            app / name,
        )
        run("patchelf", "--set-rpath", "$ORIGIN", app / name)
        if destination.exists():
            shutil.rmtree(destination)
        app.rename(destination)
    print(destination / name)
