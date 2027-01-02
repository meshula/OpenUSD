# Facts

## f-dyntex-synthetic-providers
- category: architecture
- tags: dyntex,providers,timecode,font
- about: t-proto-synthetic-providers

Implemented synthetic provider suite in include/usdDynamicTextures/SyntheticProviders.h + src/contract/SyntheticProviders.cpp, registered by RegisterSyntheticProviders: proc-timecode (TimecodeProceduralSource, deterministic RGBA8 CPU texture printing HH:MM:SS:FF with 8x8 bitmap digit/colon font, configurable frameRate/scale/padding/width/height, FormatTimecode/RenderTimecodeRgba helpers), proc-pattern (gradient/checker), proc-multipane (coherent Color+Alpha+Depth single-channel/RGBA CPU planes), proc-async (AsyncProceduralSource controllable Prefetch->Pending, CompletePendingFrame->Ready fake GpuTexturePayload with NativeFence Hgi completion, Fail/Reset), image-sequence (deterministic frame/fps time, out-of-range Unavailable), live-camera (latest-frame PushFrame, callbacks, Ready/Stale, generation). SyntheticProvidersSmokeTests 70+ checks across all providers/scheduler integration; build passes 5/5 CTests; plugin staged/deployed. Scheduler PrepareFrame fixed to prefetch current target on target change or committed lease not covering target, enabling paused/scrub target advance prefetch (found by async test).
