#!/bin/bash
# Exercise the real bridge with a synthetic frame producer. Never load the
# stock Framework with patched headers or export an incompatible SDK.
set -euo pipefail
cd "$(dirname "$0")/.."
sdk=.build/cef
if [[ -d ../scoop-cef-support/.build/macosarm64/cef-deferred_minimal ]]; then
    sdk=../scoop-cef-support/.build/macosarm64/cef-deferred_minimal
elif [[ -d .build/cef-deferred_minimal ]]; then
    sdk=.build/cef-deferred_minimal
fi
sdk=$(cd "${CEF_ROOT:-$sdk}" && pwd -P)
work=$(mktemp -d "${TMPDIR:-/tmp}/cef-deferred.XXXXXX")
trap 'rm -rf "$work"' EXIT
if ! grep -q OnAcceleratedPaintWithFrame "$sdk/include/cef_render_handler.h"; then
    echo "The frame lifetime test needs the matching deferred SDK (CEF_ROOT)." >&2
    exit 2
fi
xcrun clang++ -std=c++20 -O2 -DSC_CEF_DEFERRED -DNDEBUG -fno-rtti -fno-exceptions \
    -Wall -Wextra -Werror -Wno-unused-parameter -Wno-missing-field-initializers \
    -fobjc-arc -mmacosx-version-min=13.0 -Inative -I"$sdk" \
    -dynamiclib tests/deferred/producer.mm native/surface.cpp native/darwin/surface.mm \
    -install_name @rpath/libcef_frame_test.dylib -framework Cocoa -framework Metal \
    -framework IOSurface -Wl,-dead_strip -o "$work/libcef_frame_test.dylib"
scoop build tests/deferred --release --library-path "$work" -o "$work/test" "$@"
"$work/test"
