# Integrate native streaming video playback in Storm with preroll/scrub/readiness tests

## Goal
Run file-video provider through contract in Storm on copied hdSt; verify playback by render frames, hold-last-ready while pending, correct seek/preroll, no camera-tumble recommit, no leak under scrubbing, and latency diagnostics.

## Scope
Storm/Metal/Apple environment; no BackPlateAPI depth/alpha yet.

## Exit
Automated smoke/render proof and perf/latency report recorded.

## Done
- Added `patches/hgimetal-iosurface-import.patch` and applied H6
  `HgiMetal::CreateTextureFromIOSurface` to live `/Users/domenico/lab/USD`;
  rebuilt/installed `hgiMetal` into `/Users/domenico/usd-261029`.
- Added `src/plugin/HdStVideoTextureBridge.{h,mm}` + plugin resource
  `plugin/resources/videoTexture.glslfx`; adapter now converts GPU
  CVPixelBuffer/IOSurface YCbCr biplanar leases to RGBA `Float16Vec4` in
  Storm and flips/upload TopLeft CPU fallback payloads.
- Fixed provider Prefetch/Flush epoch coalescing bug (`_decodingEpoch`) found
  by the Storm pending/hold test.
- Added `dyntex_video_storm_smoke` (49 checks) covering direct GPU adapter
  commit/advance/lease release and full `UsdImagingGLEngine` Storm render for
  GPU zero-copy and CPU fallback paths: fallback-while-pending,
  hold-last-ready with artificial decode delay, camera-tumble no-rebind/no-
  prefetch, frame advances, rapid scrub, teardown leases zero, latency stats.
- Recorded implementation/test/perf report in `docs/video-storm-integration.md`;
  `./scripts/build.sh` passes 9/9 CTests; plugin+shader deployed live.
