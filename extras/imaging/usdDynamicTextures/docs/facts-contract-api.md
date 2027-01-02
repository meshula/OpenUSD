# Facts

## f-dyntex-contract-api-header
- category: architecture
- tags: dyntex,contract,api
- about: t-contract-api

Normative contract API authored in include/usdDynamicTextures/{Api.h,DynamicTextureTypes.h,DynamicTextureSource.h,DynamicTextureContract.h}, namespace pxr::UsdDynamicTextures, ContractABI=1. Types: SourceKey(provider/resource/useId), TimeBase, MediaRange, SourceKind/Capabilities, PlaneRole/Mask, PlaneDescriptor/Format with native YCbCr/color/alpha/origin/proxy metadata, Latency/Preroll/Cache/TimingHints, ReadinessState/Readiness, RequestUrgency/TimeSelection/AcquireRequest, SourceOpenRequest, Diagnostic/DiagnosticCodes, GpuCompletion, Cpu/Gpu texture payloads, PlanePayload variant, move-only FrameLease with idempotent LeaseReleaseToken, DynamicTextureSource (GetReadiness/Prefetch/TryAcquire/Subscribe/Unsubscribe/Flush), SourceProvider and session-scoped DynamicTextureRegistry + CreateDynamicTextureRegistry factory declaration. Contract header smoke CTest passes; plugin probe still passes after namespace update.
