# Import/rework build infrastructure for live-install plugin iteration

## Goal
Provide an out-of-tree CMake build against the live OpenUSD 0.27.2 install (`/Users/domenico/usd-261029`) that produces a loadable plugin package (`hdStDynamicTextures.dylib` + `resources/plugInfo.json`) copyable over the live prefix without rebuilding OpenUSD.

## Delivered
- Root CMakeLists.txt using installed `pxrConfig.cmake`, enforcing PXR_VERSION 2702, linking hdSt/hd/hdsi/hgi/hgiMetal/tf/plug/etc. and Apple video frameworks for future providers.
- Build/stage layout under `build/plugin/usd` and install layout under `build/stage/plugin/usd`.
- Minimal passthrough `HdDynamicTextureProbeSceneIndexPlugin` + TfType/plugin registration and exported version/ABI marker.
- `scripts/build.sh`, `scripts/deploy.sh`, `scripts/probe_plugin.py`; CTest `dyntex_plugin_probe`.
- Docs `docs/build-and-deploy.md`; plugin verified loading from build tree, staged install, and copied-over live prefix.
