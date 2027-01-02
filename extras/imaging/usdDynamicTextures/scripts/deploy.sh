#!/usr/bin/env bash
# Copy the staged plugin package over a live OpenUSD install for iteration.
#
# Usage: scripts/deploy.sh [--prefix <usd-prefix>] [--dry-run] [--check]
# Default prefix: $USD_ROOT or /Users/domenico/usd-261029
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${DYNTEX_BUILD_DIR:-$ROOT/build}"
PLUGIN_NAME="hdStDynamicTextures"
USD_ROOT="${USD_ROOT:-/Users/domenico/usd-261029}"
DRY_RUN=0
CHECK=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        --prefix)
            USD_ROOT="$2"
            shift 2
            ;;
        --dry-run)
            DRY_RUN=1
            shift
            ;;
        --check)
            CHECK=1
            shift
            ;;
        *)
            echo "unknown argument: $1" >&2
            exit 2
            ;;
    esac
done

SRC_LIB="$BUILD_DIR/stage/plugin/usd/${PLUGIN_NAME}.dylib"
if [[ ! -f "$SRC_LIB" ]]; then
    SRC_LIB="$BUILD_DIR/stage/plugin/usd/${PLUGIN_NAME}.so"
fi
SRC_RES="$BUILD_DIR/stage/plugin/usd/${PLUGIN_NAME}"
DEST_PLUGIN_DIR="$USD_ROOT/plugin/usd"
DEST_LIB="$DEST_PLUGIN_DIR/${PLUGIN_NAME}.dylib"
if [[ "$SRC_LIB" == *.so ]]; then
    DEST_LIB="$DEST_PLUGIN_DIR/${PLUGIN_NAME}.so"
fi
DEST_RES="$DEST_PLUGIN_DIR/${PLUGIN_NAME}"

if [[ ! -f "$SRC_LIB" || ! -d "$SRC_RES/resources" ]]; then
    echo "staged plugin not found under $BUILD_DIR/stage/plugin/usd; run scripts/build.sh first" >&2
    exit 1
fi
if [[ ! -d "$DEST_PLUGIN_DIR" ]]; then
    echo "destination OpenUSD plugin directory missing: $DEST_PLUGIN_DIR" >&2
    exit 1
fi

if [[ "$DRY_RUN" == "1" ]]; then
    echo "would copy $SRC_LIB -> $DEST_LIB"
    echo "would copy $SRC_RES -> $DEST_RES"
else
    mkdir -p "$DEST_PLUGIN_DIR"
    cp -f "$SRC_LIB" "$DEST_LIB"
    rm -rf "$DEST_RES"
    cp -R "$SRC_RES" "$DEST_RES"
    if [[ -d "$BUILD_DIR/stage/include/usdDynamicTextures" ]]; then
        mkdir -p "$USD_ROOT/include"
        rm -rf "$USD_ROOT/include/usdDynamicTextures"
        cp -R "$BUILD_DIR/stage/include/usdDynamicTextures" "$USD_ROOT/include/usdDynamicTextures"
    fi
    echo "deployed ${PLUGIN_NAME} + headers to $USD_ROOT"
fi

if [[ "$CHECK" == "1" ]]; then
    if [[ "$DRY_RUN" == "1" ]]; then
        echo "skip --check with --dry-run"
    else
        PYTHON_EXE="${DYNTEX_PYTHON_EXECUTABLE:-/Users/domenico/bin/miniconda3/bin/python}"
        "$PYTHON_EXE" "$ROOT/scripts/probe_plugin.py" \
            --usd-root "$USD_ROOT" \
            --plugin-resource-dir "$DEST_RES/resources" \
            --plugin-name "$PLUGIN_NAME" \
            --probe-type "HdDynamicTextureProbeSceneIndexPlugin"
    fi
fi
