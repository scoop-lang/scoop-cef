#!/bin/bash
# Export real EGL dma-bufs and feed the deferred callback without loading CEF.
set -euo pipefail
cd "$(dirname "$0")/.."
support=${SCOOP_CEF_SUPPORT_DIR:-../scoop-cef-support}
sdk=${CEF_ROOT:-"$support/.build/linux64/cef-deferred_minimal"}
if [[ ! -d "$sdk" && -z ${CEF_ROOT:-} ]]; then
    sdk=$(python3 -c 'from scripts.sdk import DEFERRED_SDK; print(DEFERRED_SDK)')
    [[ -d "$sdk" ]] || sdk=.build/cef
fi
work=$(mktemp -d "${TMPDIR:-/tmp}/cef-linux-frame.XXXXXX")
trap 'rm -r "$work"' EXIT
if ! grep -q OnAcceleratedPaintWithFrame "$sdk/include/cef_render_handler.h"; then
    # This isolated producer needs only the patched C++ declaration. Never link
    # this object to an unpatched CEF runtime.
    mkdir "$work/include"
    cp "$sdk/include/cef_render_handler.h" "$work/include"
    git -C "$work" apply --include=include/cef_render_handler.h \
        "$(realpath "$support/patches/cef-8900448-deferred-paint.patch")"
fi
"${CXX:-c++}" -std=c++20 -O2 -DSC_CEF_DEFERRED -DNDEBUG -fno-rtti -fno-exceptions \
    -Wall -Wextra -Werror -Wno-unused-parameter -Wno-missing-field-initializers \
    -fPIC -shared -Wl,-z,defs -Inative -I"$work" -I"$sdk" tests/linux/producer.cpp native/surface.cpp \
    native/linux/surface.cpp -lEGL -lGLESv2 -pthread -o "$work/libcef_frame_test.so"
scoop build tests/deferred --release --library-path "$work" -o "$work/frame-test" "$@"
"$work/frame-test"
