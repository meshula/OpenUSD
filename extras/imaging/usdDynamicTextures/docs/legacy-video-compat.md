# Legacy video asset compatibility (`UsdUVTexture` / `BackPlateAPI.image`)

Task: `t-video-legacy-compat`.

## What this enables

Stock-style USD scenes can keep using ordinary `UsdUVTexture` shader file
attributes and `UsdGeomBackPlateAPI` `backPlate:<name>:image` asset paths with
video files, without fork schema fields or hdsi/BackPlate rewrites:

- plain file paths with legacy video extensions `.mov`, `.mp4`, `.m4v`, `.qt`
  (extension matching is case-insensitive);
- absolute resolved paths and relative layer-relative asset paths (resolved by
  USD to an absolute path before the resolver sees them);
- `file://` URIs and explicit `file-video://` / `video://` source schemes;
- optional query options on legacy or explicit paths (for example
  `clip.mov?backend=cpu` or `file-video:///path/clip.mov?decodeDelayMs=100`).

Stock static image paths (`.png`, `.exr`, etc.) are declined by the resolver and
continue through the unmodified static texture path.

## Resolution path

1. `HdStMaterialNetwork::_MakeMaterialParamsForTexture` receives a
   `SdfAssetPath`/string file value for any `UsdUVTexture` node, including the
   material network that `HdSt_BackPlateSceneIndexPlugin` synthesizes from
   `BackPlateAPI` data. It calls the registered
   `HdStDynamicTextureResolver::ResolveTextureIdentifier`.
2. `HdDynamicTextureResolverAdapter` parses the path into a
   `SourceOpenRequest` (scheme/provider, resource path, query options) and asks
   the session-scoped `DynamicTextureRegistry` to resolve it.
3. `FileVideoProvider` claims explicit video providers and plain legacy paths
   by video extension, opens a `FileVideoSource`, and returns the dynamic
   subtexture identifier. No schema/hdsi changes are involved.
4. When a provider claims a path but fails to open it (missing/corrupt movie),
   the resolver now emits a `TF_WARN` with the diagnostic instead of silently
   falling through to static image loading. A true static asset that no
   provider recognizes remains silent (`SourceMissing`).

The host path that installs the session, provider, and resolver for stock
`usdview`/`usdrecord` is documented in `docs/usdview-host-bridge.md`.

## Live shader compatibility fix for RGB BackPlate

`BackPlateAPI` generates a `UsdUVTexture` node whose `r` output feeds the
depth displacement shader. That output's fallback tuple type is scalar, so
Storm generates a scalar `HdTextureLod_displacement(...)` accessor, while the
stock `backPlateSurface.glslfx` called `.r` on it and failed shader compilation
even with a plain RGB image. The live fix is:

- Patch: `patches/hdst-backplate-displacement-swizzle.patch`
- File: `/Users/domenico/lab/USD/pxr/imaging/hdSt/shaders/backPlateSurface.glslfx`
- Installed copy:
  `/Users/domenico/usd-261029/lib/usd/hdSt/resources/shaders/backPlateSurface.glslfx`
- Change: use the scalar displacement LOD result directly instead of `.r`.

This is a shader-resource-only fix (no library rebuild, no schema/hdsi API
change). It is an exploration/live-prefix patch and not part of the upstream
PR package.

## Sample scenes and checks

- Stock `UsdUVTexture` scene: `testdata/video_storm_sample.usda`
  (relative `@file_video_h264.mov@`, `UsdUVTexture` -> `UsdPreviewSurface`).
- Plain RGB `BackPlateAPI` scene: `testdata/backplate_video_sample.usda`
  (`BackPlateAPI:plate` with `asset backPlate:plate:image = @file_video_h264.mov@`,
  no alpha/depth images).

Headless C++ check (`dyntex_video_storm_smoke` now 85 checks):

- legacy plain `.mov`, `file://`, query-option path, static `.png`, unknown
  scheme, missing `.mov`, and case-insensitive extension resolution;
- full Storm render of a stock `UsdUVTexture` scene using a plain legacy path;
- full Storm render of a `BackPlateAPI` RGB scene through the resolver with
  visible first frame, new generation on frame advance, AOV change, and lease
  release on teardown.

Live `usdview` checks with the opt-in host bridge:

```sh
export PYTHONPATH=/Users/domenico/usd-261029/lib/python3.13/site-packages
export DYLD_LIBRARY_PATH=/Users/domenico/usd-261029/lib
export PXR_PLUGINPATH_NAME=/Users/domenico/usd-261029/plugin/usd
export DYNTEX_HOST_BRIDGE_PLUGIN=hdStDynamicTextures
export PXR_USDVIEW_SUPPRESS_STATE_SAVING=1

/Users/domenico/usd-261029/bin/testusdview \
    --testScript scripts/test_video_usdview_host.py \
    testdata/video_storm_sample.usda
# HOST_BRIDGE_USDVIEW_OK changed=22185 colored=1960

/Users/domenico/usd-261029/bin/testusdview \
    --testScript scripts/test_video_backplate.py \
    testdata/backplate_video_sample.usda
# HOST_BRIDGE_BACKPLATE_OK colored=1547 changed=4833
```

`./scripts/build.sh` passes 9/9 CTests; plugin + headers deployed live.

## Limits

- Color plane only: `BackPlateAPI` alpha/depth video inputs stay in the
  big-picture alpha/depth work.
- A plain RGB backplate with no depth image still logs the stock
  `HdSt` fallback warning for the empty depth texture path; rendering is
  unaffected.
- The host bridge itself remains opt-in via `DYNTEX_HOST_BRIDGE_PLUGIN`.
