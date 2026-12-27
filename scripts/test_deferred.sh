#!/bin/bash
# Exercise the real bridge with a synthetic frame producer. Never load the
# stock Framework with patched headers or export an incompatible SDK.
set -euo pipefail
cd "$(dirname "$0")/.."
sdk=.build/cef
if [[ -d .build/cef-deferred_minimal ]]; then
    sdk=.build/cef-deferred_minimal
fi
sdk=$(cd "${CEF_ROOT:-$sdk}" && pwd -P)
here=$PWD
work=$(mktemp -d "${TMPDIR:-/tmp}/cef-deferred.XXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/include"
cp "$sdk/include/cef_render_handler.h" "$work/include/"
if ! grep -q OnAcceleratedPaintWithFrame "$work/include/cef_render_handler.h"; then
    git -C "$work" init -q
    git -C "$work" apply --include=include/cef_render_handler.h "$here/patches/cef-8900448-deferred-paint.patch"
fi
grep -q OnAcceleratedPaintWithFrame "$work/include/cef_render_handler.h"
xcrun clang++ -std=c++20 -O2 -DSC_CEF_DEFERRED -DNDEBUG -fno-rtti -fno-exceptions \
    -Wall -Wextra -Werror -Wno-unused-parameter -Wno-missing-field-initializers \
    -fobjc-arc -mmacosx-version-min=13.0 -Inative -I"$work" -I"$sdk" \
    -dynamiclib tests/deferred/producer.mm native/surface.mm \
    -install_name @rpath/libcef_frame_test.dylib -framework Cocoa -framework Metal \
    -framework IOSurface -Wl,-dead_strip -o "$work/libcef_frame_test.dylib"
scoop build tests/deferred --release --library-path "$work" -o "$work/test" "$@"
"$work/test"
