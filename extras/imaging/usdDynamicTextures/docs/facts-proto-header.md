# Facts

## f-dyntex-proto-scaffold
- category: architecture
- tags: dyntex,scaffold,registry,scheduler
- about: t-proto-header

Prototype scaffold decision (docs/prototype-scaffold.md): contract subpackage lives in include/usdDynamicTextures/ and src/contract/, not inside copied hdSt, keeping public headers renderer-agnostic (no HdSt/Hgi deps) and preserving copied hdSt as clean 0.27.2 baseline for hook wiring. Added DynamicTextureScheduler.h interface types (FallbackPolicy/FallbackConfig/SchedulerConfig/FrameContext/CommitAction/CommitDecision/SchedulerStats/DynamicTextureScheduler/CreateDynamicTextureScheduler declaration; implementation owned by t-proto-scheduler-impl), implemented SessionDynamicTextureRegistry in src/contract/DynamicTextureRegistry.cpp compiled into hdStDynamicTextures plugin (CreateDynamicTextureRegistry factory, provider register/unregister/replace last-registered precedence, SourceMissing/SourceOpenFailed diagnostics), added ContractScaffoldSmoke linking plugin and validating registry/diagnostic semantics + scheduler header compile. Build passes 3/3 CTests; probe plugin staged and deployed over live prefix.
