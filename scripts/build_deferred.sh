#!/bin/bash
# Build a complete CEF distribution in an existing, matching Chromium checkout.
# The script modifies src/cef in place. CEF's own hooks also patch Chromium.
set -euo pipefail
if [[ $# -ne 1 || ! -x "$1/cef/cef_create_projects.sh" || ! -f "$1/build/config/BUILDCONFIG.gn" ]]; then
    echo "Usage: $0 /path/to/chromium/src (see patches/README.md)" >&2
    exit 2
fi
root=$(cd "$(dirname "$0")/.." && pwd -P)
src=$(cd "$1" && pwd -P)
patch_file="$root/patches/cef-8900448-deferred-paint.patch"
export GN_OUT_CONFIGS=Release_GN_arm64
export GN_DEFINES="${GN_DEFINES:-symbol_level=0 is_component_build=false}"
export DEPOT_TOOLS_UPDATE=0
cd "$src/cef"
if ! command -v autoninja >/dev/null; then
    echo "Add the matching depot_tools directory to PATH first." >&2
    exit 2
fi
xcrun metal --version
if ! git apply --reverse --check "$patch_file" 2>/dev/null; then
    git apply --check "$patch_file"
    git apply "$patch_file"
fi
# Runs version_manager.py --update --fast-check, including the C API translator.
./cef_create_projects.sh
cd "$src"
autoninja -C "out/$GN_OUT_CONFIGS" cefclient
cd "$src/cef/tools"
python3 make_distrib.py --ninja-build --minimal --arm64-build --no-symbols --no-docs --no-archive \
    --output-dir="$root/.build" --distrib-subdir=cef-deferred
cd "$root"
python3 scripts/build.py all --sdk "$root/.build/cef-deferred_minimal" --require-deferred
