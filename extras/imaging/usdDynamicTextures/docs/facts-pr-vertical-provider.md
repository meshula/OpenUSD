# Facts

## f-dyntex-pr-vertical-provider
- category: architecture
- tags: dyntex,pr,vertical,smpte,timecode,hdst
- about: t-pr-vertical-provider

Added private hdSt procedural texture resolver (procTextureResolver.h/.cpp) claiming proc-smpte:// material paths, rendering 75% SMPTE color bars (7 top bars + lower reference band) with 8x8 bitmap HH:MM:SS:FF timecode overlay via HdStDynamicUvTextureImplementation. Supports fps/frameRate, width, height, scale, padding, time fixed, timecode/showTimecode; factory HdStCreateProcTextureResolver optional injectable clock; default wall-clock elapsed. PollForUpdate tracks frame generation/no always-dirty; fixed time deterministic. Added testHdStProcTextureResolver CTest covering formatting/SMPTE pixel layout/timecode determinism/resolver lifecycle; passed in ~/usd-video-pr. Commit on dynamic-texture-hook separate from hook tests and default integration for cherry-picking.
