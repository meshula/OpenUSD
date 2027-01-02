# Add FFmpeg-backed file-video provider alternative

## Goal
Implement a second file-video provider backed by FFmpeg/libavformat/libavcodec
(on macOS assume Homebrew FFmpeg is available) behind the same dynamic texture
contract, so video decode is not Apple-AVFoundation-only. Preserve the same
contract semantics as the AVFoundation provider: exact frame/seek, scrub/Flush
coalescing, preroll/latency hints, readiness/generation, zero-copy or CPU
payload negotiation, lease lifetime/backpressure, and explicit diagnostics.

## Scope
Exploration-tree alternative provider plugin/tests; detect FFmpeg via Homebrew
prefixes/tooling at configure time with clear skip/error behavior. No core
hdSt backplate/hdsi changes.

## Exit
Provider resolves explicit/legacy video paths, decodes test videos through the
contract/scheduler, demonstrates seek/scrub/readiness/fallback and lease
lifetime, and passes its CTests alongside the AVFoundation provider.

## Done
- Added `include/usdDynamicTextures/FFmpegVideoProvider.h` and
  `src/video/FFmpegVideoProvider.cpp` using libavformat/libavcodec/swscale:
  background per-source worker, exact keyframe seek/decode-forward, sequential
  skip reuse, scrub/Flush epoch coalescing, readiness/generation/callbacks,
  bounded prefetch queue, lease lifetime/accounting, CPU RGBA8 payloads, timing
  hints, and explicit diagnostics.
- Payload negotiation: CPU backends by default; GPU/zeroCopy requests negotiate
  to CPU when `cpuFallback=true` (tracked in `cpuFallbackFrames`) and fail with
  `UnsupportedBackend` when `cpuFallback=false`; `decodeDelayMs`, `cacheFrames`
  options supported.
- CMake configure-time detection via `DYNTEX_FFMPEG_ROOT`, `brew --prefix
  ffmpeg`, and Homebrew prefixes; clear skip message, `DYNTEX_ENABLE_FFMPEG=OFF`,
  and fatal `DYNTEX_REQUIRE_FFMPEG=ON` behavior. Plugin compiles/links provider
  when found; FFmpeg 8 headers wrapped in `extern "C"`.
- Added `src/contract/FFmpegVideoProviderSmokeTests.cpp` (99 checks) covering
  resolution/legacy paths, H.264/ProRes metadata and CPU payloads, scheduler
  playback/scrub/NoChange/readiness/fallback/Flush delay, failure diagnostics,
  lease accounting, session isolation, and zero-copy negotiation.
- `./scripts/build.sh` passes 10/10 CTests (FFmpeg + AVFoundation provider tests
  alongside all existing tests); plugin + headers deployed live; docs in
  `docs/ffmpeg-video-provider.md`.
