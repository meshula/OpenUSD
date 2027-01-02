# Idealized dynamic texture contract for Storm/HdSt

Status: inception design sketch (2026-12-30). Target baseline: stock OpenUSD 0.27.2 `hdSt`.
Reference implementation: `/Users/domenico/lab/crucible/usd-video/OpenUSD` fork (video texture,
backplate alpha/depth, zero-copy Metal, bounds/resolution hints).

## 1. Why replace `IsAlwaysDirty()`

The fork's `HdStSubtextureIdentifier::IsAlwaysDirty()` forces every video texture to
re-enter the Storm load/commit cycle on every commit, whether or not a new frame is ready,
what time it is, or whether the texture is even changing. That is simple and makes video
"work", but it is the wrong contract for the use cases we care about:

- a video decoder may be seconds behind, or may have no frame at all yet;
- a procedural generator may be synchronous and always ready, or an asynchronous GPU job;
- a live camera produces a latest-frame stream, not a seekable timeline;
- hardware decode and live capture need **readiness and ownership semantics** so Storm can
  keep the last good frame, fall back, schedule preroll, or report lateness instead of
  blindly re-committing;
- a multi-plane source (color/alpha/depth) must publish frames coherently as one unit.

The contract below makes **state an explicit, queryable/observable part of the source**,
and makes **readiness, latency, and preroll first-class scheduling hints**. Storm becomes a
consumer of those facts, not an unconditional per-frame re-committer.

## 2. Core principles

1. **Sources, not file extensions.** A texture source is identified by a source key/URI or
   provider object (e.g. `video://...`, `live://camera/...`, `proc://noise/...`), resolved
   through a provider registry. File extensions are a convenience resolver for legacy
   `UsdUVTexture` / `BackPlateAPI` paths, not the contract itself.
2. **Pull model with explicit readiness.** The renderer asks for a target media time and
   observes readiness; the source does not assume a render call means "advance".
3. **Content generations, not dirty flags.** A frame/plane bundle has a monotonically
   increasing `generation` (or `contentVersion`). Storm only re-commits when the visible
   generation changes or a critical readiness transition occurs.
4. **Time is media time with validity, not stage frame convention.** Requests carry a
   media time (clock/projection result owned by caller) plus an acceptable validity range;
   the source reports which time range its ready frame covers.
5. **Zero-copy payloads with explicit GPU lifetime.** A frame is acquired as a lease that
   exposes native GPU texture/surface handles and completion fences; the renderer releases
   the lease only after its GPU work using the resource has completed.
6. **Hints are advisory; readiness is truth.** Latency, preroll, lookahead, cache budget,
   keyframe distance, and preferred proxy/LOD are scheduling hints. Correctness never
   depends on hints being accurate.
7. **Non-blocking render thread.** Decode/encode/generate work happens off the Storm
   commit path. Storm may acquire ready frames, fall back, or hold the previous frame; it
   does not block waiting for hardware decode.
8. **Session-scoped, not process-global.** Sources/registries/schedulers belong to a render
   session/context, not a process-wide singleton keyed only by file path. Multiple stages,
   multiple views, and multiple uses of one source are representable.

## 2.1 Guardrail: relationship to `UsdMedia` and project `MediaAPI`

- **No parallel USD schema.** This package is a Hydra/renderer-side contract;
  it registers no USD prim types or schema properties. `SourceKey`/`location`
  are resolver/provider lookup handles, not authored content identity.
- **USD remains authoritative for authored semantics.** Asset paths stay on the
  content schema (`UsdMedia.SpatialAudio.filePath`, `UsdShade` texture inputs,
  project `MediaAPI` content). Authored timing/playback policy stays in
  `Clock`/`MediaAPI`/`SequenceAPI`/host transport; the host/runtime turns it
  into explicit `AcquireRequest` targets/ranges. Do not duplicate
  `playbackMode`/stage timecode fields in this contract.
- **No ad-hoc authored dictionary.** `SourceOpenRequest.parameters` and
  `TimingHints` are plugin/runtime facts only; any user-facing authoring
  metadata needs typed USD schema fields/tokens. Previews/authorship reuse core
  `UsdMedia.AssetPreviewsAPI`/`AuthorshipAPI` if a content schema needs them.
- **`SourceKind` is provider taxonomy, not a USD media type.** `UsdMedia`
  currently has only concrete `SpatialAudio`; video/procedural/live sources are
  renderer providers behind this contract.

## 3. Data model (conceptual API)

**Normative C++ API (task `t-contract-api`):**

- `include/usdDynamicTextures/DynamicTextureTypes.h`
- `include/usdDynamicTextures/DynamicTextureSource.h`
- `include/usdDynamicTextures/Api.h`
- umbrella: `include/usdDynamicTextures/DynamicTextureContract.h`

Normative types are in `pxr::UsdDynamicTextures` (contract ABI `ContractABI = 1`):
`SourceKey` (provider/resource/useId), `TimeBase`, `MediaRange`,
`SourceCapabilities`, `PlaneRole`/`PlaneMask`, `PlaneDescriptor`/`PlaneFormat`,
`ProxyLevel`, `LatencyHint`/`PrerollHint`/`CacheHint`/`TimingHints`,
`ReadinessState`/`Readiness`, `RequestUrgency`/`TimeSelection`/`AcquireRequest`,
`SourceOpenRequest`, `Diagnostic`/`DiagnosticCodes`, `GpuCompletion`,
`CpuTexturePayload`/`GpuTexturePayload`/`PlanePayload`, `LeaseReleaseToken`,
`FrameLease`, `DynamicTextureSource`, `SourceProvider`,
`DynamicTextureRegistry`, `CreateDynamicTextureRegistry()`.
`FrameLease` is move-only; `Release()` and destructor are idempotent and call
the provider's `LeaseReleaseToken::Release()` once after consumer GPU work is
complete.

The conceptual sketch below records design intent; if names/signatures differ,
the headers above are authoritative. Normative readiness/generation
scheduler, fallback, latency/preroll, and multi-plane composite algorithms are
in `docs/scheduler-spec.md`; concrete stock hdSt touchpoints and minimal
upstream hooks are in `docs/hdst-integration-map.md`.

```cpp
using SourceKey      = ...;   // stable provider+resource key, e.g. URI or explicit handle
using MediaTime      = double; // in a source-declared timebase (seconds or ticks)
using MediaRange     = ...;    // [start, end) with optional open bounds

enum class SourceKind        { FileVideo, ImageSequence, Procedural, LiveCamera, Composite };
enum class PlaneRole         { Color, Alpha, Depth, Other };
enum class RequestUrgency    { Background, Preroll, RenderCritical };
enum class ReadinessState    { Unavailable, Idle, Prerolling, Pending, Ready, Stale, Failed };

struct SourceCapabilities {
  SourceKind kind;
  bool seekable;
  bool deterministic;       // offline/replay: same target -> same content
  bool realtime;            // source can miss deadlines; latest-frame semantics allowed
  bool latestFrameOnly;     // live inputs: old frames are dropped, not queued
  bool hasColor, hasAlpha, hasDepth;
  // native planes, formats, color spaces, dimensions, orientation,
  // timebase/frame rate, resolution ladder / proxies, max in-flight,
  // preferred pixel format for zero-copy handoff.
};

struct TimingHints {
  // Wall-clock time from request issue to GPU-ready, in host/steady-clock units.
  // Consumers schedule requests with lead >= latency.typical (or .max for safety).
  struct LatencyRange { double minSeconds, typicalSeconds, maxSeconds; } latency;
  double seekLatencySeconds;
  // Lead time / frames the source wants before a seek/render target is needed.
  double prerollSeconds;
  uint32_t prerollFrames;
  double preferredLookaheadSeconds; // decoder queue / cache lead
  double keyframeIntervalSeconds;   // optional GOP hint for seek cost
  std::optional<size_t> maxBytesInFlight;
  std::optional<size_t> recommendedCacheBytes;
  // Preferred proxy level for a view-dependent size hint (renderer/consumer hint).
};

enum class ReadinessState {
  Unavailable,  // source cannot currently provide this time (e.g. not open)
  Idle,         // known target, no work scheduled yet
  Prerolling,   // decoding/warming up ahead of target
  Pending,      // request in flight for this target
  Ready,        // a usable frame exists for the requested target/validity
  Stale,        // a frame exists but is outside tolerance (live source)
  Failed        // source error; fallback/diagnostic policy applies
};

struct Readiness {
  ReadinessState state;
  std::optional<MediaTime> frameTime;       // PTS/time of the ready frame
  std::optional<MediaRange> validRange;     // times this frame is acceptable for
  uint64_t generation;                      // content version of ready frame
  std::optional<double> estimatedReadyIn;   // seconds from now (if pending)
  std::optional<std::string> reason;        // diagnostic code/message
  bool hasUsableFallback;
  bool hasPreviousFrame;                    // hold-last-ready is possible
};

struct AcquireRequest {
  MediaTime target;
  MediaRange acceptableRange;
  RequestUrgency urgency;
  double deadlineSecondsFromNow;            // render deadline; 0/inf allowed by policy
  uint32_t planeMask;                       // color | alpha | depth
  // optional max LOD, desired pixel format, color space, etc.
};

struct PlanePayload {
  PlaneRole role;
  // Exactly one of these, depending on provider/consumer negotiation:
  //  - zero-copy native GPU handle/planes (e.g. HgiTextureHandle, MTLTexture/IOSurface)
  //  - CPU buffer with row stride (fallback / procedural CPU generator)
  //  - producer-provided HgiTextureHandle on shared Hgi device
  // Plus format, dimensions, channel semantics, color space, orientation,
  // alpha mode, mip/premultiply policy, and a completion fence/event/semaphore
  // signaling when producer writes to the GPU resource are visible.
  GpuCompletion completion;
};

struct FrameLease {
  SourceKey source;
  MediaTime frameTime;
  MediaRange validRange;
  uint64_t generation;
  std::vector<PlanePayload> planes;         // one coherent lease for color/alpha/depth
  // release() returns/ref-counts buffers; safe to call after GPU completion.
  LeaseHandle lease;
};

class HdDynamicTextureSource {
public:
  virtual ~HdDynamicTextureSource() = default;

  virtual SourceCapabilities GetCapabilities() const = 0;
  virtual TimingHints GetTimingHints() const = 0;

  // Non-blocking queries/observers.
  virtual Readiness GetReadiness(MediaTime target, MediaRange range) const = 0;

  // Queue/prefetch work. Must return immediately. May coalesce/drop per policy.
  virtual void Prefetch(const AcquireRequest&) = 0;

  // Attempt to acquire an already-ready frame lease. Must never block on I/O.
  // Returns Ready + lease, or a non-ready Readiness snapshot (pending/stale/...).
  virtual Readiness TryAcquire(const AcquireRequest&, FrameLease* out) = 0;

  // Change notification hookup (generation/readiness transitions) so the
  // renderer can invalidate only when displayed content actually changes.
  virtual void Subscribe(ReadinessCallback) = 0;
  virtual void Unsubscribe(...) = 0;

  // Explicit seek/flush/epoch changes for timeline jumps or live drops.
  virtual void Flush(MediaTime newestTarget) = 0;
};
```

### Scheduler (per render context/session)

- Computes `requestTime = currentTarget` and issues `Prefetch` with a lead derived from
  `max(latency.max, prerollSeconds)` and `preferredLookaheadSeconds`, respecting cache and
  in-flight byte budgets.
- On seek/scrub jump, bumps an epoch / calls `Flush`; queues preroll for `newTarget` and
  signals renderer fallback policy (hold previous frame or fallback texture).
- Tracks latency/deadline misses and exposes diagnostics/perf counters (`LateFrame`,
  `PrerollMiss`, `StaleFrameUsed`, `FallbackUsed`).
- Chooses between exact-time mode (offline/deterministic: must match target within tolerance
  or is not ready) and live/latest mode (`Stale` allowed, staleness budget).

### Readiness notification semantics (replacing `IsAlwaysDirty`)

- Storm owns a `DynamicTextureState` per material texture handle:
  - last committed `FrameLease`/generation,
  - current `Readiness` snapshot,
  - fallback state.
- `Load()`/sample-update is non-blocking:
  - asks scheduler/source `TryAcquire` for current target;
  - if a new generation is ready, prepares commit (zero-copy bind or upload);
  - if pending/prerolling/stale/fallback, keeps the previously committed generation;
  - only triggers texture-recommit/dirty when committed `generation` changes or a
    fallback-in/out transition changes visible state.
- No unconditional per-frame `IsAlwaysDirty`; on a camera-only tumble with unchanged target,
  a ready source has no new generation and no commit work.
- A readiness `Pending`/`Prerolling` transition does not dirty the texture on every poll;
  it schedules the next check/coalesces invalidations and keeps the current frame visible.
- For offline/render-farm style use, a renderer may opt into a blocking/deadline wait off
  the render thread before acquiring; the contract itself stays non-blocking.

## 4. Zero-copy and ownership semantics

- **Producer-owned GPU resources.** Hardware decode (VideoToolbox/AVFoundation), capture,
  or GPU procedural generation produces native GPU-backed surfaces (e.g. CVPixelBuffer
  backed by IOSurface, `MTLTexture`, Hgi external texture, Vulkan external memory).
- **Lease-based lifetime.** `FrameLease` keeps the underlying buffers alive. Storm consumes
  the handle until its renderer fence reports GPU completion; only then is the lease
  released back to the producer's pool/ring. Never free a surface while a GPU command
  buffer may still sample it.
- **Completion/fence contract.** `GpuCompletion` supports (per backend) HGI semaphore/event,
  native Metal event/shared event, Vulkan semaphore, or a CPU-visible ready flag for CPU
  fallback. Producer signals when texture writes are visible; consumer waits/inserts wait
  on GPU timeline (Metal `waitForSharedEvent`/fence) rather than blocking CPU.
- **Format negotiation.** Contract describes native plane layout (number of planes, YCbCr
  matrices/range, bit depth, color space, alpha premultiplication, orientation, row stride)
  so Storm can choose the best sampling/conversion path. For video, native NV12/P010/ProRes
  plane handoff avoids a CPU RGBA roundtrip; a provider may also offer a converted RGBA Hgi
  texture handle or CPU fallback if consumer/backend lacks support.
- **Ring/pool and backpressure.** Sources own a bounded ring; `TryAcquire` may return
  `Pending` when all surfaces are leased or when decode has not reached target. `TimingHints`
  tells scheduler how much lead/in-flight capacity is useful. Lease release drives reuse.
- **Device/context compatibility.** Source declares HGI/backend/device (or native device)
  compatibility; a source may expose a host-side copy/fallback if incompatible. Multi-GPU
  or DCC host mismatch is explicit, not silently guessed.

## 5. Hints: latency, preroll, lookahead, proxy

```text
Advisory, not correctness:
  latency.{min,typical,max}  -> request lead and expected miss diagnostics
  seekLatency                -> scrub/jump scheduling and fallback choice
  preroll{Frames,Seconds}    -> warm-up ahead of play start/seek
  preferredLookaheadSeconds  -> background decode/cache queue depth
  keyframeInterval           -> seek cost estimate / preroll frames
  maxBytesInFlight/cache     -> memory budget
  proxy ladder               -> view-dependent decoded resolution hint
```

- **Latency hint** describes wall-clock request→GPU-ready latency (hardware decode queue,
  capture pipeline, etc.). Scheduler requests by `t + lead`; if late, reports it and uses
  previous/fallback per policy.
- **Preroll hint** describes lead frames/seconds needed before a target is renderable
  (decoder warm-up, seek to preceding keyframe, live pipeline fill). Scheduler issues
  `RequestUrgency::Preroll` ahead and can surface preroll progress to host/UI.
- **Validity/readiness remains authoritative.** If hints underestimate cost, `Readiness`
  reports `Pending`/`Prerolling`; source may also report `estimatedReadyIn` dynamically.

## 6. Source classes

### File video (hardware decode)
- Seekable, deterministic when given exact target; `latestFrameOnly=false`.
- Multi-track/plane: color, optional alpha plane/codec, optional depth/disparity plane
  (Cinematic) all within the same lease/PTS identity when available.
- Provider owns AVAssetReader/decode session and CVPixelBuffer pool; zero-copy surfaces
  wrapped into HGI/Metal textures; completion via Metal shared event/fence.
- Preroll: seek to nearest keyframe, decode/warm up until target; latency hints from queue.
- Scrub: rapid target changes coalesce to latest request; cancel stale work; keep previous
  displayed frame until new generation ready.

### Procedural generator
- Can be synchronous CPU or async GPU compute; deterministic offline or time-driven realtime.
- Source declarations include output planes/formats, whether it writes into a Storm-provided
  target or provides own texture, and readiness (usually Ready synchronously for CPU/simple
  generators; Pending until compute fence completes for GPU jobs).
- Supports explicit dependency/version invalidation when generator parameters change, not
  unconditional dirtying.

### Live camera / capture input
- `latestFrameOnly=true`, `realtime=true`, often not seekable; frames carry capture
  timestamp and validity/staleness window.
- Readiness can be `Ready` (frame within tolerance), `Stale` (latest available outside
  tolerance; policy decides), `Unavailable` (no signal) or `Pending`.
- Preroll/latency hints describe capture pipeline delay and buffer depth; scheduler does
  not queue historical captures; ring overwrites old frames with leases respected.
- Each capture frame may supply multiple planes (color, depth/alpha matte) from same sensor
  frame with coherent timestamps.

### Composite / multi-source
- A named source may combine color from one provider, alpha matte from another, depth from
  another, all synchronized by target time/range and returned as one lease with plane roles.
- Readiness is aggregate (all required planes ready for same target; optional planes may be
  absent/fallback), with per-plane readiness diagnostics.
- This is the natural landing zone for `BackPlateAPI` `image` + `alpha:image` + `depth:image`
  and for AOV-style packed textures.

## 7. HdSt integration points (minimal ideal touchpoints)

1. **Provider registry / resolver**
   - `HdDynamicTextureRegistry` (render-session-scoped): register source factories by URI
     scheme/name/explicit key; resolve legacy asset paths by extension/hint.
   - Material network resolves texture file/asset input through registry first; if a
     provider claims it, creates a dynamic/streaming texture identifier carrying source key
     and sampling/usage options; otherwise falls back to existing static asset identifier.
   - For stock `UsdUVTexture` / `BackPlateAPI.image` compatibility, extension-based
     resolution is a resolver policy, not core contract.
2. **Texture object**
   - Evolve/add `HdStDynamicTextureObject` (or `HdStStreamingTextureObject`) holding source
     handle, scheduler state, last committed lease, readiness snapshot, fallback.
   - `Load` phase only polls/acquires/non-blocking, prepares CPU fallback or zero-copy
     payload; `Commit` phase binds/creates Hgi texture and updates generation; releases old
     lease after fence.
   - Hook into `HdSt_TextureObjectRegistry` lifecycle; texture handle registry reuses stable
     texture id even as generations change (identity is source/use, not frame number).
3. **Material network / sampler**
   - Texture descriptor carries source/use key and plane role; material node can request
     color/alpha/depth planes.
   - Sampling shader chooses path based on payload format (native YCbCr planes vs RGBA);
     conversion/fence handling in Storm, not hidden in source.
4. **Render sync**
   - Storm's render index/commit queries scheduler with target time (from host/HdSceneGlobals
     or project runtime bridge) and issues prefetch/preroll using hints before commit;
     scene changes that only change readiness don't necessarily rebuild material network.
5. **Diagnostics/perf**
   - Expose readiness/late/stale/preroll/fallback counts and source timing hints to hosts
     (usdview HUD / logs / test assertions).

## 8. Non-goals / boundaries (initial)

- Not changing core USD value resolution (`UsdAttribute.Get`); this is a Hydra/renderer
  texture-source contract.
- Not requiring a custom render delegate; Storm/HdSt first, other delegates may implement
  equivalent contracts later.
- Not making hints mandatory or globally synchronized; source-local hints compose via
  scheduler.
- Not mandating one backend: Metal first for hardware video; CPU/GL/other fallback paths
  can implement same interfaces.
- No process-global singletons keyed only by file path.

## 9. Validation plan (high level)

- Contract unit tests with synthetic deterministic sources: readiness transitions, multiple
  concurrent `TryAcquire`, lease lifetime/fences, generation bump only on content change,
  no commit when target unchanged, pending/stale/fallback policy.
- Procedural GPU source test: compute writes to texture, completion fence, no CPU readback;
  parameters change bumps generation.
- Fake hardware video provider test (or real small .mov): preroll/latency hints, seek/scrub
  coalescing, hold-last-ready while pending, exact vs latest mode, zero-copy surface reuse.
- Live source test: dropping old frames, staleness, lease backpressure, timestamp mapping.
- Multi-plane composite test: color/alpha/depth lease coherence and per-plane readiness.
- Stress/leak test: GPU completion/release of ring surfaces under rapid scrubbing and
  multiple views/stages.
- Stock compatibility tests: no regression for ordinary static textures / UDIM / Ptex /
  dynamic UV test; legacy `UsdUVTexture` image paths unaffected.

## 10. Initial open questions

- Exact ownership of the render-time target: host/project runtime callback vs
  `HdSceneGlobalsSchema.currentFrame` observer; need per-render-instance time context.
- Should provider registry live in `hdSt` or a separate `hdDynamicTexture`/`hdStream` library?
- How much format negotiation/capability querying belongs in the contract vs backend-specific
  bridge (Metal/VideoToolbox/Hgi)?
- Sync primitive abstraction across Hgi backends (HgiSemaphore? Metal shared event?
  extension to Hgi)? Check stock 0.27.2 Hgi capabilities.
- Fallback policy defaults per source kind and renderer mode.
- Relationship to OpenExec/composition/pure evaluation — contract is renderer-side side-effecting
  streaming, not USD value resolution.
- Upstream packaging: what minimal generic hooks can be proposed to OpenUSD (material-network
  provider resolution, dynamic texture object lifecycle) without carrying a fork?
