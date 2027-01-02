# Add resolver path for UsdUVTexture/BackPlateAPI.image compatibility

## Goal
Allow existing USD materials and `UsdGeomBackPlateAPI.image` asset paths with video extensions/URI schemes to resolve to streaming providers through the generic registry, without core BackPlate/hdsi rewrite.

## Scope
Resolver/hook only; alpha/depth planes are separate big-picture work.

## Exit
A stock-style `UsdUVTexture` and plain RGB `BackPlateAPI.image` scene play video through the contract without the fork schema/hdsi edits.

## Done
- Legacy asset resolution exercised through the generic resolver path:
  plain relative/resolved paths with `.mov/.mp4/.m4v/.qt` (case-insensitive),
  `file://`, explicit `file-video://`/`video://`, and query options; stock static
  extensions and unknown schemes fall through; provider-claimed open failures
  now emit a diagnostic `TF_WARN` (`HdStDynamicTextureAdapter.cpp`).
- Plain RGB `BackPlateAPI.image` renders through the stock BackPlate scene-index
  material network (`UsdUVTexture` -> resolver -> FileVideoProvider) without
  fork schema or hdsi/BackPlate changes.
- Added live shader-resource compatibility patch
  `patches/hdst-backplate-displacement-swizzle.patch` for stock
  `backPlateSurface.glslfx` scalar displacement accessor; applied to live
  source and installed prefix shader resource (no rebuild).
- Added `testdata/backplate_video_sample.usda` and
  `scripts/test_video_backplate.py`; verified live `testusdview`:
  `HOST_BRIDGE_BACKPLATE_OK colored=1547 changed=4833`, plus existing
  `HOST_BRIDGE_USDVIEW_OK changed=22185 colored=1960` for stock
  `UsdUVTexture`.
- Extended `dyntex_video_storm_smoke` to 85 checks: legacy resolver cases,
  full Storm plain-legacy-path `UsdUVTexture` render, and full Storm RGB
  `BackPlateAPI` render with frame change and lease teardown. `./scripts/build.sh`
  passes 9/9; plugin + headers deployed live; docs in
  `docs/legacy-video-compat.md`.
