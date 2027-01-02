# File-video provider (Apple AVFoundation / VideoToolbox first)

Task: `t-video-provider`.

Files:

- `include/usdDynamicTextures/FileVideoProvider.h`
- `src/video/FileVideoProvider.mm` (ObjC++, compiled with ARC on Apple)
- `src/contract/FileVideoProviderSmokeTests.cpp`
- `testdata/file_video_h264.mov` (24 frames, 64x48, 24fps H.264/4:2:0)
- `testdata/file_video_prores.mov` (12 frames, 64x48, 24fps ProRes/4:2:2)

## Provider surface

`RegisterFileVideoProvider(DynamicTextureRegistry&)` registers
`FileVideoProvider` as `file-video` (also accepts `video` and plain movie
paths with `.mov`/`.mp4`/`.m4v`/`.qt` extensions; stock asset compatibility is
covered in `docs/legacy-video-compat.md`). `FileVideoSource` is a per-source decode session; there is
no process-global playback/time/session map.

Each source opens its own `AVURLAsset`/`AVAssetTrack` metadata synchronously
(blocking open is outside the render loop; decode itself is off-thread), then
runs a dedicated worker thread with a small coalescing request queue. Render
path methods are non-blocking:

- `Prefetch` queues/coalesces a target (`RenderCritical` before lookahead
  `Preroll`; bounded queue; cache hits do not decode). `Flush` increments an
  epoch, cancels obsolete queued work, and causes the worker to discard
  in-flight stale results.
- `GetReadiness` / `TryAcquire` search the per-source frame cache for the
  target frame index and report `Pending` while the worker decodes. Same-target
  repeated requests reuse the cached frame/generation (no re-decode, no changed
  generation).
- `Subscribe`/`Unsubscribe` deliver readiness snapshots (new frame/Ready or
  decode failure) outside the source lock.
- `WaitForTargetReady` is an explicit blocking offline/test helper (not for the
  render/commit thread).

Open options (`SourceOpenRequest.parameters`):

- `backend`: `metal`/`gpu`/`zerocopy` (default) or `cpu`/`software`/`rgba`
  (also `preferredBackend == GpuBackend::OpenGL` selects CPU).
- `zeroCopy`: bool override.
- `cpuFallback`: bool; if a zero-copy decode fails to yield an IOSurface-backed
  biplanar frame, retry with CPU RGBA instead of failing the target.
- `cacheFrames`: per-source decoded-frame cache bound (default 4).

Unknown extensions/missing/corrupt files fail explicitly with
`SourceOpenFailed`; provider resolution never silently falls through.

## Payload formats

- **Zero-copy GPU (default)**:
  - `GpuTexturePayload`: `backend = Metal`, `handleType = "CVPixelBuffer"`,
    `handles[0]` is the retained `CVPixelBufferRef` pointer (use
    `FileVideoGetPixelBuffer(plane)`), `owner` retains the decoded frame while
    the lease is held, `zeroCopy = true`.
  - `PlaneDescriptor`: `Color`, `planeCount = 2` (Y + interleaved CbCr),
    `layout = YCbCrY`, `dataType = UNorm8`, `channelCount = 3`, `bitDepth = 8`,
    `colorSpace = Rec709`, `ycbcrMatrix = BT709`, `ycbcrRange = Limited`,
    `origin = TopLeft`, `encodingName = "420v"` for H.264/HEVC/4:2:0 or
    `"422v"` for ProRes/4:2:2.
  - `GpuCompletion`: `Immediate` — `AVAssetReader` returns only after the
    decoded frame is ready, so no producer GPU work is outstanding at lease
    handoff. Future Hgi/Metal external-texture import (`t-video-storm`) wraps
    the `CVPixelBuffer` into plane textures; lease tokens retain the surface
    until release.
- **CPU fallback (`backend=cpu`)**:
  - `CpuTexturePayload` with tightly packed RGBA8 (`FourChannel`, sRGB,
    `channelCount = 4`, `bitDepth = 8`, `origin = TopLeft`); decoded BGRA is
    converted to RGBA by the worker. Owner shared-ptr keeps pixel storage alive
    until lease release.

`FileVideoStats` exposes decode/reuse counts, prefetch/coalesce/flush counts,
lease created/released/active counts, decode failures, CPU fallback count, and
last/max decode wall time for tests and `t-video-storm` diagnostics.

Timing hints: latency min/typical/max, seek latency, preroll frames/seconds,
keyframe interval estimate, lookahead, and cache hints. They are advisory; the
worker/readiness state remains authoritative.

## Verification

`dyntex_file_video_provider_smoke` (`116+` checks, part of `./scripts/build.sh`)
covers:

- registry resolution for explicit `file-video` and legacy `.mov` paths,
  metadata/capabilities/hints, `SourceOpenFailed` for missing/corrupt files,
  non-video extension rejection;
- H.264 4:2:0 and ProRes 4:2:2 native biplanar zero-copy leases, IOSurface
  backing, dimensions, and plane metadata;
- scheduler playback: first bind, same-target `NoChange`/no re-decode, playing
  lookahead prefetch, target advance/new generation, `NotifyLeaseComplete`
  retirement, scrub/Flush settling on final target, non-blocking
  `Prefetch`/`TryAcquire`;
- zero-copy surface lifetime under load: four held leases stay valid while
  cache eviction decodes newer frames; release accounting returns active
  leases to zero;
- CPU fallback RGBA pixel correctness and changing frames;
- out-of-range failure fallback (`ShowFallback` -> recovery to `BindNewLease`);
- independent same-file sources at different targets (no cross-time bleed).

Alternative provider: `FFmpegVideoProvider` (`docs/ffmpeg-video-provider.md`) implements
the same contract behind FFmpeg/libavdecode with explicit CPU RGBA payload
negotiation and is built when Homebrew FFmpeg is detected.

Current limitations / next task boundaries:

- The plugin adapter now imports `GpuTexturePayload` into HgiMetal/Storm via
  `patches/hgimetal-iosurface-import.patch` + `HdStVideoTextureBridge.mm`
  (H6 local prototype) and renders in Storm; see
  `docs/video-storm-integration.md`. GPU lease completion is still the
  synchronous `WaitUntilCompleted` prototype path; async fence completion
  remains follow-up work.
- Alpha-bearing codecs, reduced-resolution/Proxy ladder decoding, and exact
  cold-frame/ProRes mip-chain features from the fork are not required for the
  first RGB file-video provider; `SourceCapabilities` currently advertises the
  native Color plane and one proxy level.
- `OpenSource` synchronously reads container/track metadata (no frame decode)
  for capabilities; decode is strictly background/off-render-thread.
