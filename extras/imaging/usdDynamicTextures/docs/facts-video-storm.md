# Facts

## f-dyntex-video-storm
- category: architecture
- tags: dyntex,video,storm,hdst,hgimetal,zero-copy,test
- about: t-video-storm

Completed t-video-storm. Added local H6 patch patches/hgimetal-iosurface-import.patch to live /Users/domenico/lab/USD hgiMetal (CreateTextureFromIOSurface + HgiMetalTexture constructor), rebuilt/installed hgiMetal to ~/usd-261029. Added src/plugin/HdStVideoTextureBridge.{h,mm} and plugin/resources/videoTexture.glslfx: adapter imports file-video CVPixelBuffer/IOSurface biplanar Y/CbCr GPU leases via HgiMetal zero-copy wraps, runs Float16Vec4 RGBA compute conversion with WaitUntilCompleted, flips/uploads TopLeft CPU fallback via HdStTextureCpuData. Fixed provider Prefetch/Flush coalescing bug with _decodingEpoch so same-target new-epoch requests aren't dropped while stale decode in flight. Added dyntex_video_storm_smoke 49 checks (direct GPU adapter commit/advance/lease release + full UsdImagingGLEngine Storm render GPU and CPU paths: fallback pending, hold-last-ready with decodeDelayMs=100, camera tumble no prefetch/rebind, frame 4/8 AOV changes, rapid scrub final frame/bounded leases, teardown leases 0, stats). Latest report: adapter firstCommit 0.073s nextFrame 0.008s; USD GPU firstFrame 0.170s binds=4 fallbacks=1 prefetches=6 dropped=2 outstanding=1 prepared=179 prerollMiss=0 late=0; CPU firstFrame 0.151s binds=4 fallbacks=1 prefetches=6 dropped=2 outstanding=1 prepared=226. build.sh 9/9 CTests pass; deployed plugin+shader live. Docs docs/video-storm-integration.md. Follow-up t-video-ffmpeg task added; t-video-legacy-compat next.
