# Facts

## f-dyntex-scheduler-implementation
- category: architecture
- tags: dyntex,scheduler,implementation
- about: t-proto-scheduler-impl

Implemented SessionDynamicTextureScheduler in src/contract/DynamicTextureScheduler.cpp (CreateDynamicTextureScheduler) matching docs/scheduler-spec.md: per-session source uses/consumers, mutex+atomic callback queue, PrepareFrame target-jump Flush/epoch/drop, latency+preroll+lookahead prefetch, coalescing and maxInFlight urgency drop/RenderCritical priority, preroll miss/late counters; TryCommit readiness validation exact/nearest/live-stale, same-generation NoChange without redundant TryAcquire, required plane validation, lease adoption/retirement, fallback policies HoldLastReady/FallbackImmediately/HoldThenFallback/Fail, diagnostics; NotifyLeaseComplete releases retiring leases once; unregister/destructor releases leases and unsubscribes last source handle; SchedulerStats counters. CommitDecision lease is std::shared_ptr<FrameLease> shared with consumer; SourceKey got operator<. SchedulerSmokeTests.cpp covers 11 scenarios/86 checks; build passes 4/4 CTests; updated plugin staged/deployed over live prefix; docs/scheduler-implementation.md records behavior, test coverage, and deferred composite/bytes/GpuCompletion backend notes.
