# Readiness, generation, scheduler, fallback, and composite specification

Task: `t-contract-scheduler`. Normative for prototype/implementation tasks.
Contract headers: `include/usdDynamicTextures/DynamicTextureTypes.h` and
`DynamicTextureSource.h` in namespace `pxr::UsdDynamicTextures`
(`ContractABI = 1`). Requirements: `docs/requirements-matrix.md`
(`DYN-REQ-001..022`).

## 1. Scope and state ownership

The scheduler is **per render session / stage / view** (no process-global
state; DYN-REQ-019). It owns:

- a set of `DynamicTextureSource` handles keyed by `SourceKey`
  (`provider/resource/useId`; two uses of one file have distinct keys),
- provider subscription slots and a thread-safe readiness event queue,
- per-texture-handle (**consumer handle**) state: requested plane mask,
  committed generation/lease, fallback/held visible state, retry/poll state,
  and last diagnostics,
- per-source-use request state: active/coalesced requests, epochs, request
  deadlines, in-flight/cache usage estimates.

A `DynamicTextureSource` owns decode/capture/compute threads and a ring/pool of
native resources. It reports state through `GetReadiness`, `TryAcquire` (never
blocking), and `Subscribe` callbacks; it never calls Storm/GPU commit from its
own threads. Callback delivery is queued and drained by scheduler
`Tick`/`PrepareFrame`/`CollectNotifications` on the render thread or a safe
scheduler thread. `DynamicTextureRegistry` is created per session and owns
provider instances; sources are shared only within that session.

## 2. Core data model

### 2.1 Handle state

```text
ConsumerHandle {
  handleId
  SourceKey sourceKey
  PlaneMask requiredPlanes        // e.g. Color
  PlaneMask optionalPlanes        // e.g. Alpha|Depth for a consumer that can fall back
  uint64_t committedGeneration = 0
  bool hasCommittedLease = false
  LeaseRecord committedLease      // lease + retire/completion state
  VisibleState visible = NoFrame  // NoFrame | Ready | HeldPrevious | Fallback
  uint64_t seenSourceEpoch = 0
  Readiness lastReadiness
  double pendingSinceTime = 0
  bool commitPending = false      // a new generation is ready for Storm commit
  Diagnostics counters
}

SourceUseState {
  SourceKey key
  shared_ptr<DynamicTextureSource> source
  SourceCapabilities capabilities
  TimingHints hints
  Readiness latestReadiness
  uint64_t sourceEpoch = 0        // increments on source re-open/reconfigure
  uint64_t requestEpoch = 0       // increments on Flush/seek epoch
  vector<PendingRequest> pending  // coalesced prefetch/acquire requests
  double lastTarget = NaN
  bool flushed = false
}
```

`LeaseRecord` holds a committed `FrameLease` until its GPU use is finished.
A replacement lease may be adopted (new generation visible) before the old
lease is released; the old lease is released once its GPU completion/release
signal is observed (`Release()`/token). Never release a lease before the
renderer fence for its last use has completed.

### 2.2 Source/consumer relationship

- Multiple consumer handles (e.g. different prims/views) may reference the
  same `SourceKey` when they want the same media use at the same time; they
  share one `SourceUseState` and requests, but each has its own committed
  generation/lease binding and fallback state. Different target times or
  retiming use distinct `SourceKey.useId` values (DYN-REQ-001/019).
- A handle requires `requiredPlanes`; `optionalPlanes` may be absent/stale
  without blocking the frame (used by composite/backplate consumers). The
  source's `SourceCapabilities.planes` must include all required planes; a
  missing required capability is a `UnsupportedPlane` diagnostic and the
  handle enters `Failed`/fallback (never retries blindly).

## 3. Readiness and generation semantics

### 3.1 Source readiness contract

`Readiness` is a snapshot at query time:

- `Unavailable`: source not open/initialized; no frame expected until external
  change/recovery.
- `Idle`: known target/context, no work scheduled yet (preroll/background may
  be issued).
- `Prerolling`: work is warming up/decoding ahead of target (seek/keyframe/GOP
  or live pipeline fill); `estimatedReadyInSeconds` optional.
- `Pending`: an acquire request is in flight for the target/validity.
- `Ready`: `frameTime`/`validRange` cover the request (within tolerance) and a
  lease can be acquired; `generation` is the content version of that frame.
- `Stale`: a usable frame exists but is outside the desired validity (live
  source/staleness or tolerance miss). Scheduler accepts a Stale lease only
  when request `TimeSelection::Latest` and live stale policy permits (section
  6); otherwise it treats it as not ready for render.
- `Failed`: source/request error (corrupt media, device lost, unsupported
  format); `reason` carries diagnostic.

Source obligations:

- `TryAcquire` never blocks and never mutates committed state of previous
  leases; it returns a fresh `FrameLease` (move-only) with a release token
  when usable.
- `generation` is monotonic non-zero for a given source epoch and must increase
  whenever visible content/format/metadata changes. Re-reporting the same
  already delivered frame must keep the same generation (so unchanged targets
  cause no Storm commit). `Flush` never rewinds generation; new source/re-open
  bumps `sourceEpoch`.
- `validRange` and `frameTime` are in the source `TimeBase`; a lease is usable
  for request `target/acceptableRange` if `frameTime`/`validRange` satisfy
  `TimeSelection` (section 4). Exact mode never substitutes a frame outside
  tolerance; Latest mode may return `Stale`.

### 3.2 Generation adoption rules (replacing always-dirty)

For each consumer handle, after `TryAcquire`/event processing a **commit
decision** is made:

| Condition | Decision | Storm action |
|---|---|---|
| New usable lease with `generation != committedGeneration` (and > committedGeneration) | `BindNewLease` | Mark handle dirty; on commit bind new lease; adopt generation; retain old lease until GPU release |
| Usable lease with same generation as committed and same visible state | `NoChange` | No dirty, no load/commit, no rebind |
| Not ready, committed lease exists, fallback policy holds previous | `HoldPrevious` | No new frame; keep committed lease visible; no generation change; no commit churn |
| Not ready/unusable, no committed lease, fallback policy has fallback | `ShowFallback` | Activate fallback texture once; mark visible state `Fallback`; no further dirty while still fallback |
| Already showing fallback and still not ready | `NoChange` | No commit |
| New ready lease after fallback | `BindNewLease` (fallback -> Ready) | One dirty transition; replace fallback |
| Required plane failed / policy says fail, no usable fallback | `ShowFallback` or `Failed` | Diagnostic + fallback/error once |

Additional rules:

- Readiness transitions `Idle -> Prerolling -> Pending` with unchanged visible
  content do **not** dirty or recommit Storm texture; they update scheduler
  state/metrics only.
- Only `BindNewLease` and `ShowFallback` (including fallback->Ready/Ready->
  fallback) cause texture handle invalidation/commit. `NoChange` and
  `HoldPrevious` are no-ops for Storm.
- A camera-only tumble or re-render with unchanged target/context and unchanged
  source generation is exactly `NoChange` (DYN-REQ-009/010).
- On `BindNewLease`, old committed lease is retained as retiring until renderer
  calls `NotifyLeaseComplete`/releases it; retirement bookkeeping never blocks
  render thread. If multiple generations arrive before a frame uses the
  intermediate lease, the newest ready generation wins; intermediate leases
  are released only after their associated GPU work (none if never used).
- On `sourceEpoch` change (source re-open/reconfigure) committed generation is
  treated as invalid/old; a fresh usable lease must arrive; old lease is held
  per fallback policy until then.

## 4. Request building and time selection

Given consumer context `(targetTime, playbackRate, playing/paused,
acceptableRange/tolerance, planeMask, preferredProxyLevel)`:

```text
AcquireRequest req;
req.targetTime = targetTime;                 // source timebase
req.acceptableRange = context.configuredRangeForHandle(source) // or derived target±tolerance
req.timeSelection = source.liveMode ? Latest
                  : (allowNearestWithinTolerance ? NearestWithinTolerance : Exact);
req.urgency = playing ? Preroll/RenderCritical per deadline : RenderCritical;
req.deadlineSecondsFromNow = max(0, context.frameDeadline - now);
req.planeMask = handle.requiredPlanes | handle.optionalPlanes;
req.preferredProxyLevel = context.viewProxyLevelOrHint;
```

- `Exact` (offline/deterministic, DYN-REQ-005): accept lease only if
  `lease.frameTime` lies in `acceptableRange` (or equals target within
  `acceptableRange` tolerance) and `lease.validRange` covers target; a frame
  outside range is not ready for commit.
- `NearestWithinTolerance`: accept nearest frame whose `frameTime` lies within
  `acceptableRange`; source must report it as Ready with exact frameTime.
- `Latest` (live): accept `Ready` when within tolerance; accept `Stale` only if
  `handle.allowStale && age <= min(source staleToleranceSeconds, handle stale
  tolerance)`; record `StaleFrameUsed` diagnostic/counter. Otherwise apply
  fallback policy.

## 5. Latency, preroll, lookahead, and budget scheduling

All hints are advisory (DYN-REQ-016..018); readiness always decides.

### 5.1 Lead computation

For a source use with `caps`, `hints`:

```text
latencyLead = max(hints.latency.typicalSeconds, hints.latency.maxSeconds)
              // SafeLeadSeconds(); if hint invalid -> 0
prerollLead = hints.GetPrerollLeadSeconds(caps.nominalFrameRate)
              // max(preroll.seconds, preroll.frames / nominalFrameRate)
lead        = max(latencyLead, prerollLead)
lookahead   = max(hints.preferredLookaheadSeconds, lead)
seekCost    = max(hints.seekLatencySeconds, hints.preroll.keyframeIntervalSeconds)
```

If `caps.realtime`/`latestFrameOnly` and playhead is live (no meaningful
future target), keep requesting only current/latest target; latest-frame
sources should not queue historical work.

### 5.2 Plan on frame/playhead update

On `SetTimingContext` / `PrepareFrame(now, target...)`:

1. If target changed beyond tolerance (`delta` or `seek`):
   - bump `requestEpoch`; cache/in-flight obsolete requests for this use are
     cancelled/dropped (scheduler calls `source.Flush(newestTargetHint)` once
     per burst/jump or on explicit host command);
   - schedule a `Preroll` request for the new target with urgency `Preroll` if
     paused/seeking or `RenderCritical` if a frame deadline is immediately due.
2. Steady playback:
   - compute `futureTarget = target + playbackRate * lookahead` (clamped to
     source duration if known); issue `Prefetch` for targets needed within the
     lookahead horizon at cadence bounded by source frame rate/tolerance.
   - Requests for near targets get `RenderCritical` when their scheduled
     deadline (render time minus lead) falls inside current frame window;
     farther requests get `Preroll` then `Background`.
   - Do not issue duplicate requests for same source/use target within
     `max(epsilon, 0.5 / nominalFrameRate)`; coalesce keeping highest urgency
     and latest deadline/target.
3. Paused/scrub: only current target; `Prefetch` with `Preroll`/`RenderCritical`
   as needed; no future-window flood.
4. Respect budgets:
   - `maxInFlightRequests`: `min` of non-zero `caps.maxInFlightRequests` and
     scheduler config; `maxInFlightFrames` similarly; `hints.cache` byte/frame
     budgets bound queued/held frames.
   - When over budget, drop/coalesce in priority order `Background` >
     `Preroll` > `RenderCritical` (never drop current RenderCritical for a
     background request); if `RenderCritical` cannot be issued due to lease
     starvation, emit `LeaseStarvation` and apply fallback policy.
5. Diagnostics:
   - `PrerollMiss` when a `Preroll`/jump target's expected ready time
     (`now + seekCost/max latency`) passes before ready;
   - `LateFrame` when render deadline passes for a RenderCritical target;
   - both are counters/diagnostic events, not fatal errors.
   - `estimatedReadyInSeconds` updates effective deadline estimates.

### 5.3 Commit-time check

At each render/commit check for consumer handle (called after `PrepFrame`):

```text
for each handle:
  r = source.GetReadiness(req.target, req.acceptableRange)   # snapshot
  if usable potential:
     r2 = source.TryAcquire(req, &lease)
     if lease present:
        decision = DecideCommit(handle, r2, lease)
        if BindNewLease:
           adopt lease/generation; enqueue dirty handle for Storm commit
        else:
           lease.Release()   # duplicate/same-generation or rejected lease
     else:
        decision = DecideFallback/Hold(handle, r2)
  ...
```

Important: `TryAcquire` is only called when a handle is due for a commit check
(new target/epoch, readiness callback indicating potential readiness/
generation, or periodic commit poll if needed). A handle whose last decision
was `NoChange`/`HoldPrevious` and whose target/source state has not changed is
not polled/dirtied each frame; readiness subscriptions wake affected handles
only. Implementations may poll on commit only for active/dirty handles or when
readiness callback marks `needsCheck`.

## 6. Fallback and stale policies

`SchedulerConfig` per session/handle:

```text
enum class FallbackPolicy {
  HoldLastReady,          // default: keep last committed lease; if none, fallback
  FallbackImmediately,    // use fallback whenever not ready (no stale hold)
  HoldThenFallback,       // hold previous up to fallbackAfterSeconds, then fallback
  Fail                    // no fallback texture; report failure (texture invalid)
};
struct FallbackConfig {
  FallbackPolicy policy = HoldLastReady;
  double fallbackAfterSeconds = 0.0; // for HoldThenFallback/inactivity
  bool allowStale = true;            // live source stale lease acceptance
  double maxStaleSeconds = 0.0;      // <= source staleTolerance if >0
  bool fallbackDiagnosticOnUse = true;
};
```

Decision table (not ready/failed/stale-unaccepted):

- `hasCommittedLease` and policy allows hold (`HoldLastReady`, or
  `HoldThenFallback` within timeout) -> `HoldPrevious`, visible `HeldPrevious`,
  no commit.
- No committed lease, or policy is `FallbackImmediately`, or
  `HoldThenFallback` timeout elapsed -> `ShowFallback` (if fallback configured)
  or `Failed`; mark visible fallback once and emit `FallbackUsed` if configured.
- `allowStale` + `Latest` + Stale lease within tolerance -> `BindNewLease`
  with `StaleFrameUsed` diagnostic (generation still monotonic).
- `Fail` with no usable frame -> mark invalid/failure; clear committed lease
  when safe (after release), emit `SourceFailed`/`Failed`.

When a new ready lease arrives while holding/fallback, `BindNewLease` adopts
it, clears held/fallback flags, and schedules old lease retirement. Fallback
resource/null handling is consumer-owned (e.g. Storm default texture).

## 7. Multi-plane / composite sources

Two levels are supported:

### 7.1 Single source returning multiple planes

`FrameLease.planes` carries role-tagged `PlanePayload`s (`Color`, `Alpha`,
`Depth`, `Other`). All planes in a lease share `frameTime`, `validRange`,
`generation` and are acquired/released as one unit (DYN-REQ-012). Each plane has
its own `GpuCompletion`; consumer waits on each used plane's completion before
sampling. Missing optional planes are simply absent from `planes`; required
plane absence makes lease unusable.

### 7.2 Composite source (synchronizing separate providers)

A composite source/scheduler wrapper combines child sources by roles:

- **Required vs optional:** consumer specifies required roles (e.g. Color) and
  optional roles (e.g. Alpha, Depth). Child providers may be distinct sources
  (e.g. color movie + alpha matte + Cinematic depth movie, or live color +
  depth sensor).
- **Membership:** `capabilities.planes` = union; `timeBase` must agree across
  children (provider/composite resolves scale differences); on mismatch emit
  `SourceUnsupported`/diagnostic and mark failed.
- **Aggregate readiness:**
  - any required child `Failed` -> `Failed`;
  - if any required child is `Pending`/`Prerolling`/`Idle`, aggregate is
    `Prerolling` if none Pending else `Pending` (or `Unavailable` if all
    unavailable; `Stale` if all required usable but at least one Stale and
    policy accepts; otherwise `Ready` when all required usable and at least
    Ready);
  - optional child states never block aggregate readiness; missing/stale
    optional plane omitted with per-plane diagnostic counters; if optional
    plane present changes, aggregate generation increments.
- **Synchronization:** request target/range sent to all children; each child
  acquired with its own request. If required leases arrive at different times,
  acquired ready child leases are held (not released) until all required
  siblings are ready for the same target/epoch; if a sibling becomes stale/
  target changes/epoch flushes, held leases released and re-requested. Do not
  mix gusts/targets outside acceptable range; optional lease omitted if it
  doesn't satisfy target tolerance.
- **Aggregate generation:** composite lease has its own monotonic generation
  incremented whenever any included plane's child generation changes, required
  set changes, or optional plane appears/disappears; commit rules apply to
  aggregate generation. `frameTime`/`validRange` = synchronized target time /
  intersection of required planes' validRanges (intersect with optional
  included planes where present; if intersection empty, not ready).
- **Aggregate hints:**
  - latency `min/typical/max` = max across participating children (parallel
    pipelines; conservative);
  - `seekLatencySeconds`/`preroll`/`preferredLookaheadSeconds` = max;
  - `keyframeIntervalSeconds` = max;
  - cache budgets = sum (bounded by parent scheduler budget);
  - `maxInFlight` = min non-zero if child-prescribed? Prefer scheduler config +
    per-child limits; never exceed any child's max in-flight;
  - proxy ladder intersection/preferred from Color child.
- **Aggregate lease release:** composite `LeaseReleaseToken` owns child
  `FrameLease`s; when consumer calls composite lease `Release()` (after GPU
  work), it releases all child leases exactly once. If a composite attempt is
  cancelled before assembly, release all held child leases in reverse order.
  Consumer GPU sync waits each included plane's `GpuCompletion` before sampling
  it; a pending optional plane can be omitted this generation and added later
  with a generation bump.
- **Backplate example mapping:** Color required; Alpha optional (absent =>
  opaque); Depth optional (absent => flat card/no displacement). Backplate
  consumer asks for color+optional alpha+depth; if depth provider pending,
  renders flat card without blocking color playback and commits displacement
  only when depth plane generation appears; all from coherent timestamped
  composite leases. (Implementation belongs to big-picture phase.)

## 8. Threading, callbacks, and notifications

- `Source.Subscribe` callbacks may fire from provider threads; scheduler
  enqueues `(sourceKey, sourceEpoch, readiness/generation snapshot)` into a
  mutex-protected/concurrent queue and records wakeup flags. Callback itself
  must not call Storm/GPU or block on render thread.
- On `Tick/PrepareFrame/CommitCheck`, scheduler drains queue, updates
  `SourceUseState.latestReadiness`, marks affected consumer handles
  `checkNeeded` (only if readiness state/generation/validity/epoch changed),
  and triggers request planning.
- Scheduler public operations (`PrepareFrame`, `TryCommitHandle`,
  `NotifyLeaseComplete`, `Flush`, `RegisterSource`) are serialized per session
  render thread; provider `Prefetch`/`TryAcquire`/`Flush` are thread-safe and
  non-blocking. No source locks held while invoking callbacks.
- Metrics/diagnostics thread-safe counters: `FallbackUsed`, `StaleFrameUsed`,
  `PrerollMiss`, `LateFrame`, `LeaseStarvation`, `SourceFailed`,
  `UnsupportedPlane`, plus counters for requests issued/coalesced/dropped/ready
  and leases acquired/released/outstanding.

## 9. Test vectors (prototype acceptance)

Synthetic clock/source tests must cover at least:

1. **Steady unchanged target:** ready gen=1 committed; second frame same
   target/gen -> `NoChange`; zero extra TryAcquire/bind/dirty; camera-only
   re-render no load/commit.
2. **New generation:** target advances, source returns gen=2 -> one
   `BindNewLease`; old lease release only after `NotifyLeaseComplete`;
   outstanding release count reaches 0.
3. **Pending hold:** gen=1 committed, next request Pending -> `HoldPrevious`,
   no dirty; when gen=2 ready -> `BindNewLease`, generation increments once.
4. **First-frame fallback:** initially Pending/no lease -> `ShowFallback` once;
   repeated Pending -> `NoChange`; ready -> one fallback->Ready bind.
5. **Rapid scrub/seek coalescing:** targets 0, 10, 20, 30 within one frame;
   `Flush` called with newest target, obsolete pending requests dropped, final
   ready lease bound; no lease leak/old-generation bind; `PrerollMiss`/late
   diagnostics recorded when delays injected.
6. **Latency/preroll lead:** source hints typical/max=0.1s, preroll 4 frames
   @24fps, lookahead 0.2s; scheduler prefetches future target ~target+lead,
   issues Preroll on pause/seek, respects urgency; synthetic readiness change
   drives commit; hints wrong => readiness still governs (no premature bind).
7. **Exact vs Latest:** deterministic source Exact rejects early/late frame
   (stays Pending/held); live Latest accepts stale within budget only with
   `allowStale`, emits `StaleFrameUsed`; beyond budget falls back/holds.
8. **Budgets:** maxInFlight/bytes budget drops Background before Preroll/
   RenderCritical; starving RenderCritical emits `LeaseStarvation` and applies
   fallback; no deadlock.
9. **Composite required/optional:** Color ready + Depth pending with Depth
   optional -> composite Ready with Color plane only (flat policy); Depth
   ready later -> generation bump includes both; if Depth required, composite
   Pending until both; per-plane completion tokens awaited; composite release
   releases all child leases once.
10. **Composite failure/cancel:** required child Failed -> aggregate Failed;
    optional Failed -> Ready with diagnostic; cancel during assembly releases
    held leases; repeated cycles outstanding leases 0.
11. **Multi-view/multi-stage isolation:** two scheduler sessions same
    `SourceKey` with different targets each get independent generations/leases
    and no cross-time leakage.
12. **Callback/thread stress:** provider callbacks from worker threads,
    concurrent Prefetch/TryAcquire/Flush/Subscribe; state transitions
    deterministic and no use-after-free; readiness snapshots monotonic.
13. **Source epoch/flush reset:** re-open source bumps `sourceEpoch`; old
    committed lease held until new ready; generation never rewinds; stale old
    callback from prior epoch ignored.

## 10. Implementation notes for prototype

- Keep scheduler core in `src/contract/` (platform-neutral, testable without
  Hgi/Storm); integrate to hdSt in `t-proto-hdst-wiring`.
- Provide deterministic manual clock/event hooks for tests; avoid wall-clock
  coupling in scheduler logic except caller-supplied `now`.
- `CreateDynamicTextureRegistry()` implementation and provider registration can
  live in prototype; scheduler tests can construct sources directly or via
  registry.
- The scheduler must own enough lease bookkeeping to guarantee exactly-once
  release under RapidScrub/Cancel/Retire paths; assert counters in tests.
