# Port AVFoundation/VideoToolbox decode behind file-video provider with zero-copy Metal surfaces/fences

## Goal
Reuse fork `videoDecodeSession` ideas behind contract provider: exact frame/seek, keyframe/GOP latency/preroll hints, zero-copy CVPixelBuffer/IOSurface/MTLTexture handoff with completion/fence, ring/backpressure, native YCbCr plane metadata, CPU/fallback path.

## Scope
Apple-first provider plugin in exploration tree; no core hdsi/backplate changes.

## Exit
Provider tests cover playback, scrub/preroll/latency, zero-copy surface lifetime under load, and failure fallbacks.

## Done
- Added `include/usdDynamicTextures/FileVideoProvider.h` and
  `src/video/FileVideoProvider.mm` (ObjC++/ARC, Apple only): AVFoundation/
  VideoToolbox file-video provider with per-source background decode worker,
  coalescing request queue, Flush epoch cancellation, cache-hit generation
  reuse, per-source frame cache/ring, readiness callbacks, and advisory timing
  hints.
- Zero-copy leases expose `GpuTexturePayload` (Metal, handleType
  `CVPixelBuffer`, retained IOSurface-backed pixel buffer in owner,
  completion Immediate) with native biplanar YCbCr plane metadata
  (`420v` H.264/HEVC, `422v` ProRes) and `FileVideoGetPixelBuffer` helper.
  Explicit `backend=cpu` path converts BGRA to RGBA8 CPU fallback; automatic
  CPU retry on zero-copy decode failure is supported via `cpuFallback`.
- Tests: `dyntex_file_video_provider_smoke` (116+ checks) with generated
  fixtures `testdata/file_video_h264.mov` (24 frames, 64x48, 24fps H.264 Main
  4:2:0) and `testdata/file_video_prores.mov` (12 frames, 64x48, 24fps ProRes
  4:2:2). Covers registry/extension resolution, missing/corrupt diagnostics,
  H.264+ProRes zero-copy metadata/IOSurface, scheduler playback/no-change/
  lookahead/target advance/scrub/Flush/NotifyLeaseComplete, non-blocking
  Prefetch/TryAcquire, held-lease surface lifetime across cache eviction,
  CPU RGBA pixel correctness, out-of-range fallback/recovery, and independent
  same-file sources.
- `./scripts/build.sh` passes 8/8 CTests (including the new file-video smoke
  test); provider docs in `docs/file-video-provider.md`.
- Deferred to `t-video-storm`: HgiMetal/Storm zero-copy import of
  `GpuTexturePayload` plus GPU lease completion fence and rendered proof.
