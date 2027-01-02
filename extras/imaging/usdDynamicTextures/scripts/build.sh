#!/usr/bin/env bash
# Configure, build, stage, and test the dynamic texture plugin against the live
# OpenUSD install. Defaults to the current live prefix; override USD_ROOT.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${DYNTEX_BUILD_DIR:-$ROOT/build}"
USD_ROOT="${USD_ROOT:-/Users/domenico/usd-261029}"
PYTHON_EXE="${DYNTEX_PYTHON_EXECUTABLE:-/Users/domenico/bin/miniconda3/bin/python}"
GENERATOR="${DYNTEX_CMAKE_GENERATOR:-Ninja}"
if [[ "$GENERATOR" == "Ninja" ]] && ! command -v ninja >/dev/null 2>&1; then
    GENERATOR="Unix Makefiles"
fi

cmake -S "$ROOT" -B "$BUILD_DIR" \
    -G "$GENERATOR" \
    -DCMAKE_BUILD_TYPE="${CMAKE_BUILD_TYPE:-Release}" \
    -DUSD_ROOT="$USD_ROOT" \
    -DDYNTEX_PYTHON_EXECUTABLE="$PYTHON_EXE" \
    -DCMAKE_INSTALL_PREFIX="$BUILD_DIR/stage"

cmake --build "$BUILD_DIR" -j "${DYNTEX_JOBS:-4}"
# Build-tree probe through CTest.
ctest --test-dir "$BUILD_DIR" --output-on-failure

# Exercise install rules into build/stage (what deploy.sh copies).
cmake --install "$BUILD_DIR"

# Validate the installed/staged package layout too.
"$PYTHON_EXE" "$ROOT/scripts/probe_plugin.py" \
    --usd-root "$USD_ROOT" \
    --plugin-resource-dir "$BUILD_DIR/stage/plugin/usd/hdStDynamicTextures/resources" \
    --plugin-name "hdStDynamicTextures" \
    --probe-type "HdDynamicTextureProbeSceneIndexPlugin"
