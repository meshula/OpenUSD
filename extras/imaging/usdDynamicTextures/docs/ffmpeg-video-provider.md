# FFmpeg-backed file-video provider

Task: `t-video-ffmpeg`.

Files:

- `include/usdDynamicTextures/FFmpegVideoProvider.h`
- `src/video/FFmpegVideoProvider.cpp`
- `src/contract/FFmpegVideoProviderSmokeTests.cpp`
- CMake options/detection in `CMakeLists.txt`

## Provider surface

`RegisterFFmpegVideoProvider(DynamicTextureRegistry&)` registers
`FFmpegVideoProvider` under the provider name `ffmpeg-video` (also accepts the
explicit `ffmpeg://`/`ffmpeg-video://` schemes and, when no other provider
claims them, plain legacy video paths with `.mov`/`.mp4`/`.m4v`/`.qt`
extensions). The AVFoundation provider remains the `file-video` provider; both
can coexist in a session:

- explicit `file-video://` routes to AVFoundation when registered;
- explicit `ffmpeg-video://`/`ffmpeg://` routes to FFmpeg;
- plain legacy paths go to the last registered file-video provider, so
  register only the desired default provider for legacy asset scenes.

`FFmpegVideoSource` opens container/stream metadata synchronously at open time
(no frame decode) and runs a per-source background worker using
`libavformat` demux, `libavcodec` decode, and `libswscale` RGBA conversion.
There is no process-global playback/time/session state.

Contract semantics:

- **Exact frame/seek**: target seconds map to exact frame index; backward or
  distant forward jumps seek to a keyframe (`av_seek_frame` with
  `AVSEEK_FLAG_BACKWARD`, decoder flush) and decode forward to the requested
  frame. Sequential forward targets within a bounded skip window continue
  from the current decoder position.
- **Scrub/Flush coalescing**: `Prefetch` queues/coalesces RenderCritical before
  Preroll; `Flush` increments the epoch, clears pending work, and causes
  in-flight stale decodes to be discarded. Same-target cached requests reuse
  frames without re-decoding.
- **Readiness/generation**: `Unavailable`, `Idle`, `Pending`, `Ready`,
  `Failed`, and `Stale` states, ready frame time/range, monotonic generation,
  callbacks, and failure bookkeeping match the AVFoundation provider.
- **Payload negotiation**: this alternative currently produces CPU RGBA8 Color
  planes (`FourChannel`, UNorm8, sRGB, TopLeft, tightly packed). It advertises
  CPU upload backends (OpenGL/Hgi/Metal). Query options:
  - `backend=cpu|software|rgba` selects CPU payloads.
  - `backend=metal|gpu|zerocopy` or `zeroCopy=true` requests GPU zero-copy;
    with `cpuFallback=true` (default) the source negotiates down to CPU RGBA
    and accounts frames in `cpuFallbackFrames`; with `cpuFallback=false`
    `OpenSource` fails explicitly with `UnsupportedBackend`.
  - `cacheFrames` (default 4), `decodeDelayMs` (deterministic pending/preroll
    test hook).
- **Lease lifetime/backpressure**: CPU pixel buffers are owned by the decoded
  frame/lease token; cache eviction never frees a held lease; active/created/
  released lease counts are exposed in `FFmpegVideoStats`. `Prefetch` uses a
  bounded queue and RenderCritical-before-Preroll priority.
- **Diagnostics**: missing/corrupt/unsupported files return explicit
  `SourceOpenFailed` diagnostics with FFmpeg error text; zero-copy-only
  requests return `UnsupportedBackend`; out-of-range targets report
  `Unavailable`/`ShowFallback` and recover.

Timing hints expose latency range, seek latency, preroll frames/seconds/keyframe
interval estimate, preferred lookahead, and cache frame/byte recommendations.

## Configure-time detection

The provider is built when FFmpeg headers and `libavformat`, `libavcodec`,
`libavutil`, `libswscale` are found. Detection checks `DYNTEX_FFMPEG_ROOT`,
then `brew --prefix ffmpeg` if `brew` is on PATH, then common Homebrew prefixes
(`/opt/homebrew/opt/ffmpeg`, `/usr/local/opt/ffmpeg`, ...). Behavior:

- found: configure prints the include/lib locations and builds both the plugin
  provider and `dyntex_ffmpeg_video_provider_smoke` CTest;
- not found: configure prints a clear skip message and omits FFmpeg
  provider/tests (`-DDYNTEX_ENABLE_FFMPEG=OFF` disables deliberately);
- `-DDYNTEX_REQUIRE_FFMPEG=ON`: configure fails with an explicit error if
  FFmpeg is missing.

The FFmpeg 8 headers are wrapped in `extern "C"` in
`FFmpegVideoProvider.cpp` because the installed FFmpeg headers do not provide
their own C++ linkage guard.

## Tests

`dyntex_ffmpeg_video_provider_smoke` (**99 checks**) runs alongside the
AVFoundation `dyntex_file_video_provider_smoke` in `./scripts/build.sh` (now
**10/10 CTests**):

- explicit `ffmpeg-video`, plain `.mov`, `file://`, ProRes, missing/corrupt
  videos, non-video extensions, and explicit `file-video` non-claiming;
- CPU RGBA payload metadata/stride/alpha and frame 0/20 pixel changes from the
  H.264 fixture;
- GPU-linked decode gradients use link order `avcodec avutil` (avoid undefined
  symbols; add `swscale` where needed);
- exact scheduler playback from frame 0 to frame 3, same-target NoChange,
  playing lookahead prefetch, readiness callbacks, and lease retirement through
  `NotifyLeaseComplete`;
- rapid scrub 10 -> 2 -> 6 settles on frame 6 with Flush, bounded leases, and
  non-blocking `Prefetch`/`TryAcquire`;
- `decodeDelayMs` pending state + repeated `Flush` new-epoch settling;
- out-of-range `ShowFallback`/`Unavailable` and recovery;
- independent same-file sources at different target times;
- zero-copy negotiation: `backend=metal` with fallback on CPU vs explicit
  `UnsupportedBackend` when fallback disabled.

## Limits

- FFmpeg provider currently decodes to CPU RGBA only; VideoToolbox zero-copy
  hardware surfaces through FFmpeg are future work. CPU payloads work through
  the existing Storm `HdStTextureCpuData` upload path.
- Audio/subtitle tracks and alpha/depth planes are out of scope here.
