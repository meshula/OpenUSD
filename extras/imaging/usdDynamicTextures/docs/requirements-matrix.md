# Requirements and scenario matrix

Task: `t-frame-requirements`. Companion to `docs/dynamic-texture-contract.md`.
Requirement IDs are normative for contract/prototype tasks.

## 1. Requirements

### 1.1 Source identity and resolution

- **DYN-REQ-001 (source identity):** Every dynamic texture source has a stable
  identity/provenance (`SourceKey`: provider + resource/use identity), not just
  a file extension. Multiple uses of the same underlying file/stream at
  different target times must be distinguishable (per-source/use key, not
  process-global file path map).
- **DYN-REQ-002 (provider resolution):** A session-scoped provider registry
  resolves explicit source keys, URI schemes, and legacy asset paths (extension
  policy) to a source/provider. Resolution failure is explicit/diagnostic,
  never silently falls through to a misleading static image.
- **DYN-REQ-003 (capabilities):** A source declares capabilities: kind,
  seekable/deterministic/realtime/latest-frame-only, plane roles, native
  formats/color spaces/dimensions/orientation, timebase/frame rate, proxy
  ladder, max in-flight/ring hints, backend/device compatibility.

### 1.2 Time and requests

- **DYN-REQ-004 (explicit target time):** Renderer/host requests carry an
  explicit media target time (e.g. seconds/ticks in source timebase) plus an
  acceptable validity range/tolerance. No hidden "stage frame / clip fps"
  convention in the texture contract.
- **DYN-REQ-005 (deterministic vs live mode):** Offline/deterministic sources
  must produce the frame for the requested target within tolerance or report
  not-ready (no wrong-frame substitution). Live/latest-frame sources may expose
  `Stale` readiness with a staleness budget; policies are explicit per
  request/mode.
- **DYN-REQ-006 (non-blocking render path):** The render/commit path never
  blocks on decode/capture/GPU work. `Prefetch` and `TryAcquire` return
  promptly; any blocking wait is an explicit off-render-thread host/offline
  option with a deadline.
- **DYN-REQ-007 (seek/flush/epoch):** Target jumps (scrub/loop/restart/live
  drop) cancel/coalesce obsolete work (epoch/flush) without leaking leases or
  decoding obsolete queues; previous ready frame remains usable while pending.

### 1.3 Readiness, generations and invalidation

- **DYN-REQ-008 (readiness state machine):** Source exposes `Readiness` with
  states `Unavailable`, `Idle`, `Prerolling`, `Pending`, `Ready`, `Stale`,
  `Failed`, including ready frame time/valid range, generation, estimated time
  to ready, fallback/previous-frame flags, and reason/diagnostic where useful.
- **DYN-REQ-009 (generation-based commit):** Every new coherent frame/plane
  bundle has a monotonic content `generation`. Storm re-commits/rebinds only
  when the committed generation changes or a fallback/readiness transition
  changes visible state; no unconditional `IsAlwaysDirty` pass.
- **DYN-REQ-010 (readiness notifications / targeted invalidation):** Readiness
  transitions and generation changes are observable/subscribable so Storm or
  scheduler can invalidate only affected handles without polling every texture
  on every frame; unchanged camera tumble with unchanged target causes no
  texture load/commit.
- **DYN-REQ-011 (hold/fallback policy):** Pending/stale/unavailable/failed
  transitions keep the last committed ready frame by default where policy
  allows, or use an explicit fallback texture; recovery to fresh generation is
  seamless. Failures surface diagnostics and never crash/poison texture cache.

### 1.4 Payload, zero-copy, formats and ownership

- **DYN-REQ-012 (coherent frame lease):** A ready frame is acquired as a lease
  containing one or more role-tagged planes (Color/Alpha/Depth/Other) sharing
  frame time, valid range and generation; optional per-plane availability and
  composite aggregate readiness are defined.
- **DYN-REQ-013 (zero-copy native payload):** Payload supports backend-native
  GPU handles/surfaces/planes (e.g. Metal/IOSurface or Hgi external texture)
  without mandatory CPU readback/copy; provider/host negotiates supported
  backend/device and plane layouts (e.g. biplanar YCbCr vs RGBA, float depth).
- **DYN-REQ-014 (GPU synchronization):** Producer writes are synchronized with
  consumer via explicit completion primitive (fence/semaphore/shared event or
  documented backend equivalent) waited/inserted on GPU timeline; no hidden CPU
  stalls in steady-state playback.
- **DYN-REQ-015 (lease lifetime and reuse):** Underlying surfaces/buffers stay
  alive until Storm GPU work completes and release is signaled; ring/pool reuse
  honors leases; repeated scrub/seek and multiple consumers do not leak
  GPU/CPU memory or use freed surfaces. CPU upload fallback uses stock
  `HdStTextureCpuData`/Hgi texture creation path.

### 1.5 Hints: latency, preroll, lookahead, proxy

- **DYN-REQ-016 (latency hint):** Source reports advisory latency range
  (min/typical/max) and seek/cold-start cost; scheduler uses it to issue
  requests ahead of render and to report late frames. Hints never gate
  correctness; actual readiness wins.
- **DYN-REQ-017 (preroll hint):** Source reports preroll lead (frames/seconds)
  and any keyframe/GOP/warm-up behavior. Scheduler issues `Preroll` requests
  ahead for play start/seek and can expose preroll readiness/progress.
- **DYN-REQ-018 (lookahead/cache/proxy hints):** Source reports preferred
  lookahead, max in-flight, recommended cache bytes/frames, and proxy/LOD
  preferences; scheduler respects budgets and view-dependent hints where
  available without requiring them.

### 1.6 Session, concurrency, determinism, diagnostics

- **DYN-REQ-019 (session isolation):** Sources, schedulers, readiness state and
  time contexts are per render session/stage/view; multiple stages or views and
  repeated use of the same source coexist. No process-global last-stage-frame or
  per-file-only timing registry as correctness mechanism.
- **DYN-REQ-020 (thread safety):** Provider decode/load can run off-thread;
  state transitions and lease/registry operations are thread-safe; GPU
  create/commit calls follow backend thread rules. Race/stress tests cover
  concurrent acquire/release/subscribe.
- **DYN-REQ-021 (deterministic diagnostics/perf):** Diagnostic codes/counters
  for missing source, unsupported type/backend, pending/stale/fallback use,
  late frame, preroll miss, lease starvation/leak, invalid capability. Offline
  deterministic runs are reproducible for identical target times/capabilities.
- **DYN-REQ-022 (stock compatibility / regression):** Additions preserve
  existing static UV/UDIM/Ptex/field/dynamic-UV behavior and public stock
  OpenUSD plugin boundaries; integration hooks are generic/provider-agnostic
  and minimal-upstream candidates, not video/backplate-specific core logic.

## 2. Scenario matrix

| Scenario | Source kind / planes | Timing mode | Key requirements | Expected observable |
|---|---|---|---|---|
| S1 Video playback | FileVideo, Color (+RGBA provider path) | Deterministic/seekable | 001,004,006,008-010,012-018 | Smooth frames at target; no per-frame commit when target/generation unchanged; latency/preroll honored |
| S2 Video scrub/seek | FileVideo | Deterministic, rapid jumps | 005,007,015,016-017 | Obsolete requests coalesce; previous frame held; no leaks; preroll/seek cost reported |
| S3 Same clip two uses | FileVideo ×2 uses same path different target times | Deterministic | 001,002,019 | Independently keyed sources; different frames simultaneous; no global path collision |
| S4 Hardware zero-copy | FileVideo, native biplanar GPU planes | Deterministic/realtime | 012-015,020 | No CPU readback; fence/lease respected under stress; correct color/dimensions |
| S5 Alpha/depth bundle | Composite/FileVideo, Color+Alpha+Depth | Deterministic/realtime | 012,015,017 | Coherent PTS/generation; per-plane readiness; flat/fallback depth policy if depth pending |
| S6 Procedural CPU | Procedural, Color | Deterministic | 003,008-013 | Ready synchronously or generation bump on parameter change; no stale cache |
| S7 Procedural GPU | Procedural, Color(+Other) | Deterministic/realtime | 012-015,020 | Compute writes texture; fence completion; zero-copy handoff; no CPU wait |
| S8 Image sequence | ImageSequence, Color | Deterministic/seekable | 001,003-005,016-017 | Frame-index/timebase equivalence; stateless seek; tests deterministic |
| S9 Live camera | LiveCamera, Color (+depth optional) | Latest-frame/realtime | 003,005-008,017-020 | Old frames dropped; Stale within budget; ring/backpressure; capture latency hints; no seek claim |
| S10 Live + staleness policy | LiveCamera | Realtime | 005,011,021 | Stale vs Ready transitions and fallback/hold policy produce diagnostics/metrics |
| S11 Failure/recovery | Any | Any | 002,008,011,021 | Missing/corrupt/device-loss -> Failed diagnostic/fallback; recovery yields new generation |
| S12 Strict stock/no hooks | Any | Any | 022 | Existing texture paths unaffected; hooks optional/generic; fallback CPU path works where backend lacks zero-copy |
| S13 Multi-view/multi-stage | FileVideo/Procedural | Both | 019,020 | Two sessions drive same source/resource independently without global frame bleed |
| S14 Camera-only tumble | FileVideo/Procedural | Deterministic | 009,010 | No target change => no new generation, no load/commit churn |
| S15 Budget pressure | FileVideo | Deterministic | 015,016-018 | In-flight/cache budget respected; lease starvation reported; no deadlock/leak |
| S16 BackPlate RGB image | FileVideo via BackPlateAPI.image | Deterministic | 001-005,022 | Stock material-network path resolves source; no alpha/depth required; plain RGB only |

## 3. Explicit non-goals / deferred at this frame

- Full BackPlate alpha/depth consumer implementation is big-picture
  (`ph-big-picture`), not a prerequisite for the contract prototype.
- Production DCC adapters/audio device/LED hardware/distributed sync remain
  deferred; contract only defines provider/stream semantics.
- Cross-platform decoder implementation beyond Apple first is deferred, but
  contract types and CPU synthetic providers must stay platform-neutral.
- Editing core USD value resolution (`UsdAttribute.Get`) is out of scope.
