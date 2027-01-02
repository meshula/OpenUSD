# Facts

## f-dyntex-video-ffmpeg-done
- category: architecture
- tags: dyntex,video,ffmpeg,provider
- about: t-video-ffmpeg

Completed t-video-ffmpeg. Added include/usdDynamicTextures/FFmpegVideoProvider.h + src/video/FFmpegVideoProvider.cpp (libavformat/libavcodec/swscale): per-source worker, exact AVSEEK_BACKWARD keyframe seek + decode-forward, sequential forward reuse, Prefetch coalescing/Flush epoch, readiness/generation/callbacks, bounded queue, lease lifetime/stats, CPU RGBA8 payloads, timing hints, explicit missing/corrupt SourceOpenFailed + GPU-only UnsupportedBackend diagnostics. CMake detects FFmpeg via DYNTEX_FFMPEG_ROOT/brew --prefix/Homebrew prefixes with clear skip, DYNTEX_ENABLE_FFMPEG=OFF, DYNTEX_REQUIRE_FFMPEG=ON; wrapped FFmpeg 8 headers in extern "C". Added FFmpegVideoProviderSmokeTests.cpp (99 checks) covering resolution/legacy paths, H264/ProRes metadata+CPU payload pixels, scheduler playback/scrub/NoChange/readiness/fallback/Flush delay, failure diagnostics, lease accounting, session isolation, zero-copy negotiation. build.sh 10/10 CTests pass; deployed plugin+headers live; docs docs/ffmpeg-video-provider.md.
