# Scheduler implementation notes

Task: `t-proto-scheduler-impl`.

Implementation: `src/contract/DynamicTextureScheduler.cpp`
(`CreateDynamicTextureScheduler` in the `hdStDynamicTextures` plugin library).
Normative behavior: `docs/scheduler-spec.md`. Tests:
`src/contract/SchedulerSmokeTests.cpp` (`dyntex_scheduler_smoke`, 86 checks).

## Implemented behavior

- Per-session `SessionDynamicTextureScheduler`; source uses keyed by
  `SourceKey`, provider callback queue per source use (mutex-protected
  enqueue + `std::atomic` wake flag; callbacks do not invoke renderer/GPU),
  consumer handles own committed/retiring leases and visible state.
- `PrepareFrame(FrameContext)`:
  - drains provider readiness notifications,
  - resolves per-source target override or default target,
  - detects target jumps (> tolerance or epsilon), bumps `requestEpoch`, drops
    obsolete pending requests, calls `source->Flush(newestTarget)`, resets
    preroll/late flags,
  - computes `lead = max(latency.SafeLeadSeconds(), preroll frames/rate)`,
    lookahead `max(preferredLookaheadSeconds, lead)` capped by configured
    max lookahead (never below lead),
  - schedules current-target prefetch when uncommitted/waiting/fallback and
    future `target + playbackRate*lookahead` prefetch while playing/seekable,
  - coalesces same target/epoch requests, applies in-flight count budget
    (RenderCritical > Preroll > Background; dropped lower/equal urgency
    counted; RenderCritical starvation counted),
  - tracks preroll miss when target remains uncommitted past
    `seekLatency + lead`.
- `TryCommit(handleId)`:
  - non-blocking `GetReadiness`, required capability/plane checks, exact vs
    nearest tolerance vs live Latest/Stale acceptance (stale budget from
    fallback config or source stale tolerance),
  - same-generation readiness returns `NoChange` without calling `TryAcquire`
    (no redundant acquisition/recommit),
  - `TryAcquire` success validates required plane roles from lease; rejects
    duplicate/invalid/older-generation leases and releases them immediately,
  - accepted lease adopts monotonic generation, moves previous committed lease
    to retiring list, clears fallback/held/failed state; decision carries
    `std::shared_ptr<FrameLease>` (shared with consumer), stale diagnostic
    `StaleFrameUsed`,
  - `HoldPrevious`, `ShowFallback` (once), `Failed` (once) decisions with
    FallbackPolicy `HoldLastReady` / `FallbackImmediately` /
    `HoldThenFallback` timeout / `Fail`; fallback/hold diagnostics and counts,
  - late-frame counter when render deadline passed while unready.
- `NotifyLeaseComplete`: releases all retiring leases exactly once; current
  committed lease remains until replaced/unregistered.
- `UnregisterConsumer`/destructor: releases committed and retiring leases,
  unsubscribes source when last handle for that source use is removed.
- `SchedulerStats`: frame/prefetch/coalesce/drop/lease acquire+release+
  outstanding/bind/hold/fallback/stale/preroll-miss/late/lease-starvation/
  source-failed counters.

## Test coverage (`SchedulerSmokeTests.cpp`)

1. Bind/no-change/same-generation no extra `TryAcquire`, retirement on
   `NotifyLeaseComplete`, cleanup on unregister.
2. Pending holds previous; recovery binds next generation; hold counter not
   re-incremented on repeated polls.
3. First-pending fallback once, fallback->ready transition.
4. `HoldThenFallback` timeout -> fallback/retire.
5. `FallbackImmediately` fallback/retire.
6. `Fail` policy decision/diagnostic/NoChange afterwards.
7. Latency/preroll/lookahead prefetch, coalescing, RenderCritical budget
   precedence/drop, future lookahead prefetch, preroll miss, late frame.
8. Live stale acceptance within budget, rejection beyond budget/disabled.
9. Multi-plane required/optional: color-only satisfies required color/optional
   depth; missing required plane rejects lease, releases it, emits
   `UnsupportedPlane`/fallback and no outstanding lease.
10. Multi-view scheduler isolation, callback queue visibility on next tick,
    lease retirement, zero outstanding leases after unregister.
11. Explicit flush and target-jump flush/epoch request drop, newest flush
    target.

## Notes / deferred

- Composite source synchronization (`docs/scheduler-spec.md` §7.2) is
  represented by the contract/scheduler lease model; concrete composite source
  implementation belongs to synthetic-provider/big-picture tasks (lease moves
  coherent multi-plane bundles through the same generation/commit rules).
- `SchedulerConfig.maxBytesInFlight` is exposed as a config hint, but precise
  byte accounting awaits provider/frame size metadata (pending synthetic/
  provider/hdSt wiring work).
- GPU completion/fence primitives are represented by `GpuCompletion` and
  scheduler retirement (`NotifyLeaseComplete`); real backend wait/signal
  integration is owned by hdSt wiring/video provider tasks.
