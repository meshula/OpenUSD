# Contract -> hdSt integration map and minimal upstream hooks

Task: `t-contract-hdst-map`. Baseline: copied stock OpenUSD 0.27.2 hdSt
(`pxr/imaging/hdSt`, source `/Users/domenico/lab/USD` commit `8cf766887`) and
installed headers `/Users/domenico/usd-261029/include/pxr/imaging/{hdSt,hgi}`.
Contract API: `include/usdDynamicTextures/DynamicTextureContract.h`.
Scheduler: `docs/scheduler-spec.md`.

## 1. Integration goals and constraints

- Keep hdSt/OpenUSD hooks **generic**: no video/backplate/Apple-specific logic in
  core; no new USD schema, no prim types, no change to `UsdAttribute.Get` value
  resolution, no issue of `IsAlwaysDirty`.
- The plugin (`hdStDynamicTextures`) implements the contract
  (`DynamicTextureRegistry`, scheduler, source/provider adapters, dynamic
  texture object adapter) out-of-tree.
- For RGB streaming baseline, standard Storm `UsdUVTexture` / backplate-generated
  `UsdUVTexture` is the material path. Multi-plane alpha/depth material mapping
  and backplate geometry are big-picture/post-baseline; the contract payload is
  ready for them.
- Stock static texture paths (asset UV/UDIM/Ptex/field/dynamic UV) remain
  behavior-identical when no dynamic resolver claims a path.

## 2. Existing stock touchpoints (from `docs/hdst-baseline-map.md`)

| Stage | Stock location/API | What we need from it |
|---|---|---|
| Material sync | `HdStMaterial::Sync` -> `HdStMaterialNetwork::ProcessMaterialNetwork` -> `_MakeMaterialParamsForTexture` (`materialNetwork.cpp`) | Intercept `file` string/`SdfAssetPath` after `_ResolveAssetPath`, before static `_GetSubtextureIdentifier`, to ask a session resolver for an `HdStTextureIdentifier` |
| Texture allocation | `HdStMaterial::_ProcessTextureDescriptors` -> `HdStResourceRegistry::AllocateTextureHandle` -> `HdSt_TextureHandleRegistry::AllocateTextureHandle` -> `HdSt_TextureObjectRegistry::AllocateTextureObject` | Dynamic subtexture identifier derives from `HdStDynamicUvSubtextureIdentifier` -> `HdStDynamicUvTextureObject` cached by stable identifier |
| Texture object | `HdStDynamicUvTextureObject` (`dynamicUvTextureObject.h/.cpp`) + `HdStDynamicUvTextureImplementation` (`Load` parallel, `Commit` serial, `IsValid`) | Adapter implementation stages leases/payload and updates GPU texture; public getters for `HdStResourceRegistry`/`Hgi` needed for zero-copy/backend paths |
| Commit loop | `HdStRenderDelegate::CommitResources` -> `HdStResourceRegistry::Commit` -> `HdSt_TextureHandleRegistry::Commit` -> `HdSt_TextureObjectRegistry::Commit` (`textureObjectRegistry.cpp:221`) | Need a non-always-dirty poll hook: only add dynamic textures whose implementation reports a ready new generation/critical transition; stock dirty file-path/`MarkTextureObjectDirty` logic remains |
| Material parameter injection (existing alternative) | `_MakeMaterialParamsForTexture` accepts a `VtValue` holding an explicit `HdStTextureIdentifier` (including custom `HdStDynamicUvSubtextureIdentifier`) | Could inject identifiers via a scene-index/material data-source plugin without modifying `materialNetwork.cpp`; still needs readiness-driven refresh hook below |
| Scene globals/time | `HdSceneGlobalsSchema.currentFrame` populated by stock `UsdImagingGLEngine`; no per-source target context | Host/resolver must set explicit scheduler target time(s); sceneGlobals may be a convenience adapter only |
| Hgi/HgiMetal | `Hgi::CreateTexture(desc)` with CPU `initialData`; `HgiTexture::GetRawResource` read-only; no external-texture import or semaphore/fence API | CPU upload path works stock; true zero-copy external GPU payload/fence needs small generic Hgi extension (or a local prototype bridge) |

## 3. Proposed hdSt integration architecture

### 3.1 Session context and resolver

Add a session-scoped, plugin-implemented resolver interface to hdSt:

```cpp
// pxr/imaging/hdSt/dynamicTextureResolver.h (new generic hook)
class HdStDynamicTextureResolver
{
public:
    virtual ~HdStDynamicTextureResolver() = default;

    /// Called once at the start of CommitResources before texture commit,
    /// allowing prefetch/preroll ticks for the current frame context.
    virtual void PrepareFrame() {}

    /// Called by HdStMaterialNetwork for a texture node's file input when
    /// resolved to a string/asset path. Return true and fill outIdentifier to
    /// claim the source; return false to fall through to stock static paths.
    virtual bool ResolveTextureIdentifier(
        const std::string &filePath,
        const VtValue &fallback,
        HdStTextureIdentifier *outIdentifier) = 0;
};
```

- `HdStResourceRegistry` (or `HdStRenderDelegate`) owns an optional
  `std::shared_ptr<HdStDynamicTextureResolver>` with setter/getter
  (`GetDynamicTextureResolver()` / `SetDynamicTextureResolver(...)`), scoped to
  one render delegate/resource registry session. Plugin sets an implementation
  that wraps our `DynamicTextureRegistry` + scheduler; no process-global
  singleton keyed by file path.
- The plugin's resolver:
  1. builds `SourceOpenRequest` from `filePath` (extension/URI policy),
     fallback, and session options;
  2. resolves/opens a `DynamicTextureSource` via the session
     `DynamicTextureRegistry` (caching per key);
  3. returns an `HdStTextureIdentifier` with a custom
     `HdStDynamicUvSubtextureIdentifier` subclass carrying the source key +
     session context/implementation pointer;
  4. returns false if no provider claims the source (static path untouched).
- The custom identifier has **stable hash/identity** for a given source key/use
  (source generation is not part of identity; otherwise texture cache/batching
  churns). Provider/codec/parameter options that affect identity are part of
  the identifier; runtime generation lives in adapter state.
- `PrepareFrame()` is called by `HdStRenderDelegate::CommitResources` before
  `_resourceRegistry->Commit()`; host sets frame context/target times on the
  scheduler/context before rendering (project runtime maps `P`/Clock/MediaAPI to
  `AcquireRequest.targetTime`; stage-frame convenience adapter is optional and
  hosted outside core).
- **Pure-plugin alternative (less core hook):** a custom `HdSceneIndexPlugin`
  can wrap material prim data sources and replace the `UsdUVTexture.file`
  parameter value with a `VtValue(HdStTextureIdentifier(...))` using a plugin
  custom subtexture identifier; stock `materialNetwork.cpp` already accepts
  this. It avoids `dynamicTextureResolver.h` + material-network hook but
  requires duplicating material-network traversal/wrapping in each host's
  scene-index chain and is more fragile across Storm ordering. Recommended:
  upstream the explicit resolver hook; keep VtValue route as fallback/proof.

### 3.2 Material-network hook

Inside `_MakeMaterialParamsForTexture`, after resolving `filePath` string and
before `_GetSubtextureIdentifier`:

```cpp
if (HdStDynamicTextureResolver *resolver =
        resourceRegistry ? resourceRegistry->GetDynamicTextureResolver()
                         : nullptr) {
    HdStTextureIdentifier dynamicId;
    if (resolver->ResolveTextureIdentifier(
            filePath, _GetFallbackForNode(node, sdrNode, outputName),
            &dynamicId)) {
        useTexturePrimToFindTexture = false;
        texParam.textureType = HdStTextureType::Uv; // or resolver op
        textureId = dynamicId;
        // skip stock Udim/Ptex/static dispatch
    }
}
```

- Requires threading `HdStResourceRegistry*` down `_MakeMaterialParamsForTexture`
  / `_MakeParamsForInputParameter` / `_GatherMaterialParams` (already present in
  `ProcessMaterialNetwork`; fork's diff shows the exact plumbing).
- If resolver returns false, stock code executes unchanged. Explicit
  `VtValue(HdStTextureIdentifier)` path remains accepted before/after.
- `HdStTextureIdentifier.filePath` remains the asset path token for fallback
  diagnostics/stats; fallback value passed through to
  `HdStTextureIdentifier` as today.

### 3.3 Dynamic texture implementation extension

Add generic lifecycle hooks to `HdStDynamicUvTextureImplementation`
(`dynamicUvTextureImplementation.h`):

```cpp
class HdStDynamicUvTextureImplementation
{
public:
    virtual ~HdStDynamicUvTextureImplementation() = default;
    virtual void Load(HdStDynamicUvTextureObject *textureObject) = 0;
    virtual void Commit(HdStDynamicUvTextureObject *textureObject) = 0;
    virtual bool IsValid(const HdStDynamicUvTextureObject *textureObject) = 0;

    /// Non-blocking, main-thread poll before load/commit. Return true iff the
    /// texture needs Load()/Commit() this cycle (e.g. new content generation
    /// or fallback transition). Default false preserves stock behavior.
    virtual bool PollForUpdate(HdStDynamicUvTextureObject *) { return false; }

    /// Called when the dynamic texture object is destroyed/collected so
    /// implementations can release staged/held leases/resources.
    virtual void OnTextureObjectDestroyed(HdStDynamicUvTextureObject *) {}
};
```

Add public accessors on `HdStDynamicUvTextureObject` (delegating to base
protected helpers): `HdStResourceRegistry *GetResourceRegistry() const` and
`Hgi *GetHgi() const` (needed by plugin implementation for zero-copy/backend
work; CPU upload can use existing `CreateTexture`/`SetCpuData` only).

Change `HdSt_TextureObjectRegistry::Commit()` to poll dynamic objects before
building the load/commit set:

```cpp
for (const auto &entry : _textureObjectRegistry) {
    const auto &obj = entry.second.value;
    if (auto *dyn = dynamic_cast<HdStDynamicUvTextureObject *>(obj.get())) {
        if (auto *impl = dyn_identifier->GetTextureImplementation()) {
            if (impl->PollForUpdate(dyn)) {
                result.insert(obj);   // only when implementation says work is needed
            }
        }
    }
}
```

(Or track dynamic objects in a dedicated vector on allocation to avoid scanning
all textures; either is minimal and generic. This is **not** `IsAlwaysDirty`:
`PollForUpdate` returns false on unchanged targets/generations and pending
states with unchanged visible content.)

Change `HdStDynamicUvTextureObject::~HdStDynamicUvTextureObject()` to call
`impl->OnTextureObjectDestroyed(this)` (before/during `_DestroyTexture` as
appropriate) so held leases/staged data are retired; retire any GPU-backed
lease after consumer completion per contract/scheduler.

### 3.4 Adapter implementation behavior (plugin side)

The plugin implements `HdStDynamicUvTextureImplementation` +
`HdStDynamicUvSubtextureIdentifier` per source use:

- Per-object adapter state: source handle, scheduler handle, staged lease for
  this commit cycle, committed generation/lease, fallback flag, retire list.
- `PollForUpdate(textureObject)` (main thread): calls scheduler's
  `Prepare/AttemptCommit` for this handle's target context (non-blocking);
  returns true iff decision is `BindNewLease` or visible fallback transition.
  On `BindNewLease`, stages acquired `FrameLease`; old committed lease moves to
  retire once new commit/GPU use is scheduled. On pending/hold returns false
  (no dirty, no load/commit).
- `Load(textureObject)` (parallel, thread-safe): consumes staged immutable
  payload. CPU payload -> build `HdStTextureCpuData` with owner memory;
  GPU payload -> stage native handle/fence descriptor; no scheduler/GPU calls
  that violate threading. Failure -> mark loader error so Commit uses fallback.
- `Commit(textureObject)` (serial, main thread): for a new generation:
  release/destroy old GPU binding as needed, `CreateTexture(desc)` (CPU upload)
  or import native GPU texture (Hgi extension; section 4) and insert producer
  completion wait; `GenerateMipmaps` if requested; store committed lease.
  Fallback transition -> create/use stock fallback texture (black/fallback
  value) once; clear on ready generation. `IsValid` returns whether a valid
  GPU texture/fallback is available.
- `OnTextureObjectDestroyed`: cancel staged lease, retire committed lease via
  scheduler (GPU-safe release), remove scheduler handle; idempotent.
- Lease release ordering: new lease adopted -> old lease moved to retiring;
  renderer/GPU fence completion -> `NotifyLeaseComplete` -> old lease
  `Release()`; destructor path also releases once. Never free native surface
  while a submitted GPU command may sample it.

### 3.5 Time/target context

- The scheduler's target time per source/use comes from the host/project
  runtime (`Evaluator`/`RuntimeSession` mapping USD Clock/MediaAPI/SequenceAPI
  to media time) or from a host adapter. `HdStDynamicTextureResolver`/plugin
  context is the session-scoped holder; host sets frame context before
  render/commit.
- Stock `HdSceneGlobalsSchema.currentFrame` is populated by 0.27.2 and can be
  a convenience source for simple "stage timecode == clip time" demo hosts, but
  is **not** the contract's correctness model (no global path/time map).
- Multiple render delegates/views each have their own resource registry +
  resolver/context/scheduler: same source key at different target times works
  independently.

## 4. Zero-copy and GPU synchronization hooks

### 4.1 CPU fallback (stock-compatible, prototype path)

- `HdStDynamicUvTextureImplementation::Load` builds `HdStTextureCpuData`
  descriptor with CPU pixels (owned by provider/adapter until upload); `Commit`
  calls `textureObject->CreateTexture(desc)` (Hgi uploads) and
  `GenerateMipmaps` as needed.
- No Hgi or hdiMetal changes required; stock `HdStTextureCpuData` path as in
  `testHdStDynamicUvTexture.cpp`.
- Suitable for synthetic procedural CPU providers and as fallback for missing
  GPU path; not zero-copy for hardware video/live camera.

### 4.2 Zero-copy native payload + completion

Contract payload provides `GpuTexturePayload` (backend/handleType/handles/
owner) + `GpuCompletion` (fence/semaphore/event). Stock Hgi cannot import
external textures or express completion; add a small generic backend extension:

- **Hgi extension (candidate):**
  - generic import entry point, e.g.
    `Hgi::CreateTextureFromNative(const HgiTextureDesc&, const HgiNativeTextureHandle&)`
    or backend-tagged struct exposing native texture/planes/IOSurface, with
    ownership retained by caller until `Hgi::DestroyTexture`;
  - abstract GPU completion primitive (semaphore/fence/event handle) with
    producer signal / consumer wait/insert on backend timeline, or an Hgi
    extension interface `HgiNativeTextureBridge` queried from backend;
  - HgiMetal implementation wraps `id<MTLTexture>`/IOSurface (fork's
    `CreateTextureFromExternalTexture`/`CreateTextureFromIOSurface` and
    CVMetalTextureCache path are a working reference, ~250 lines);
    HgiGL/Vulkan can initially return unsupported -> provider uses CPU fallback
    or another backend; no core video-specific code.
- Plugin adapter maps `GpuTexturePayload`/`GpuCompletion` to Hgi extension:
  - maps native handles to Hgi texture handle(s) through backend bridge;
  - inserts consumer wait/signal on Hgi/GPU timeline before sampling;
  - retains provider `owner` + lease until GPU completion callback;
  - for multi-plane native payloads (e.g. Y + CbCr), either provider supplies
    converted RGBA or a shader/consumer path samples separate plane textures;
    baseline RGB can require provider RGBA or single-plane native texture to
    keep first integration simple.
- Prototype staging: CPU upload path first (`t-proto`), zero-copy Hgi/Metal
  bridge in `t-video` with a local Hgi patch or generic hook implementation;
  document any temporary plugin-only/prototype bridge rather than putting
  Apple/video logic in hdSt.

## 5. Minus/hook scope table (bounded upstream delta)

| Hook | Files | Est. diff | Required? | Notes |
|---|---|---|---|---|
| H1 Dynamic texture resolver interface + resource registry setter/getter | new `hdSt/dynamicTextureResolver.h`; `resourceRegistry.{h,cpp}` | ~50 lines | Required for recommended hook route | Generic resolver callback; no contract/video types in hdSt header (forward declare `HdStTextureIdentifier`) |
| H2 Material-network resolver call + resourceRegistry param plumbing | `materialNetwork.{h,cpp}` (+ helper signatures `_MakeMaterialParamsForTexture`, `_MakeParamsForInputParameter`, `_GatherMaterialParams`) | ~50–70 lines | Required (unless using scene-index VtValue injection) | Falls back to stock static dispatch; explicit `VtValue(HdStTextureIdentifier)` remains |
| H3 Dynamic implementation poll/destroy hooks + registry poll | `dynamicUvTextureImplementation.h`, `dynamicUvTextureObject.{h,cpp}`, `textureObjectRegistry.cpp` | ~40–60 lines | Required for readiness/generation-driven commit | No always-dirty: PollForUpdate returns true only on new generation/critical transition |
| H4 Public dynamic texture object `GetResourceRegistry()`/`GetHgi()` getters | `dynamicUvTextureObject.h` | ~10 lines | Required for GPU/backend adapters (CPU path may avoid) | Exposes protected base access safely |
| H5 `PrepareFrame` call in `HdStRenderDelegate::CommitResources` | `renderDelegate.cpp` (calls resolver) | ~5 lines | Optional/recommended | Lets resolver/scheduler prefetch/preroll before commit loop |
| H6 Hgi native texture import + completion/fence primitive (generic); HgiMetal impl | new/modified `hgi` interface + `hgiMetal` texture/sync bridge | ~100–300 lines depending on backend | Required for zero-copy; **not** required for CPU/synthetic prototype | Fork's external texture wrappers are reference only; keep generic/video-agnostic |
| H7 (fork reference) extension-only subtexture registry + validation | `subtextureIdentifierRegistry.*`, `materialNetwork.cpp` | ~300 lines fork shape | **Not needed** if H1/H2 used; optional alternative | Contract prefers explicit session resolver/source keys over extension-only dispatch |
| Backplate hdsi alpha/depth changes | `hdsi/backPlateSceneIndex.cpp`, `backPlateVideoDepthSamplerRegistry` | ~900 lines | **Not in foundation** | Big-picture multi-plane consumer; not required for RGB |
| `BackPlateAPI` schema default/docs | `usd/usdGeom/schema.usda`, generated/header | ~120 lines | **Not in foundation** | Content authors explicit values; docs upstream separately |
| `HdSt_VideoPlaybackRegistry`, `IsAlwaysDirty`, core video shader, camera framing registry | fork plugin/core | large | **Not imported** | Replaced by contract/scheduler/source hints |

Total **generic hdSt hook delta for CPU/prototype** (H1–H5): roughly **150–200
lines** across few files, with no video/backplate/Apple dependencies. Zero-copy
adds H6 backend/Hgi work (~100–300 lines) as a separate bounded capability.

## 6. Stock compatibility and regression invariants

- If resolver not installed or returns false for a path, stock material
  network/static texture path (asset/UDIM/Ptex/field/fallback/batching) is
  byte-for-byte behaviorally unchanged.
- Existing `testHdStDynamicUvTexture.cpp` behavior remains: subclasses that do
  not override `PollForUpdate` never get polled dirty; `OnTextureObjectDestroyed`
  default no-op; explicit `HdStTextureIdentifier` material parameter still
  accepted.
- No schema/library/ABI change to USD/sdf/usdImaging; only additive hdSt/hgi
  headers/functions; resolver pointer defaults null.
- No global state keyed by file path or stage; multiple render delegates each
  own resolvers/schedulers; static `HdSt_TextureObjectRegistry` dirty paths
  unchanged.
- Batching: source key stable in texture identifier; generation changes do not
  change `HdStTextureIdentifier` hash, so `HdStMaterial`'s first-sync vs
  later-sync texture hash batching remains stable and does not rebatch per
  frame. (Stock comment in `material.cpp` explicitly wants dynamic textures to
  become path-stable batches.)
- CPU payload upload copies before Hgi texture creation; provider lease/lifetime
  rules still honored (no use-after-free of staged CPU bytes).

## 7. Verification plan for prototype (`ph-proto`)

1. **Header/unit tests (no renderer):** contract smoke already exists; add
   scheduler state-machine tests from `docs/scheduler-spec.md` §9 using fake
   sources/clocks; verify generation/invalidation/fallback/budget/composite/
   release exactly-once counts.
2. **CPU dynamic texture integration:** implement plugin `HdStDynamicTextureResolver`
   + adapter + custom `HdStDynamicUvSubtextureIdentifier`; create a USD scene
   with `UsdUVTexture` referencing a synthetic procedural path claimed by
   resolver (e.g. `proc://...`); render/commit via `HdSt` test harness or
   `usdrecord`/usdview; verify color texture appears/updates only on generation
   changes, unchanged target yields no `PollForUpdate` load/commit, pending
   holds previous/fallback, scrubbing coalesces and releases leases.
3. **Static regression:** run existing stock texture tests (if built) or a
   static UV/PNG render check plus existing dynamic UV test expectations
   against patched hdSt: resolver absent -> identical behavior.
4. **Session isolation:** two resolver/scheduler contexts (two render
   delegates/resource registries or scheduler instances) claim same source key
   with different target times; verify no cross-target frame leakage.
5. **BackPlate RGB hook check:** author scene with `UsdGeomBackPlateAPI.image`
   referencing resolver-claimed source; confirm stock `HdSt_BackPlateSceneIndex`
   output reaches resolver/material path with no hdsi changes. (Alpha/depth
   mapping deferred to `ph-big-picture`.)
6. **Zero-copy video (`ph-video`):** with H6/HgiMetal extension, verify native
   CVPixelBuffer/IOSurface/Metal texture handoff + completion fence + lease
   release under scrub/stress; compare CPU fallback path correctness.

## 8. Open decisions recorded for next phase

- Whether H1/H2 resolver hook vs scene-index explicit `HdStTextureIdentifier`
  injection is the preferred prototype path (recommend H1/H2; keep injection as
  fallback if upstream hook is not yet built into live prefix).
- How prototype builders get patched hdSt hooks into the live install: apply
  the small patch to `/Users/domenico/lab/USD` and rebuild/install
  `libusd_hdSt.dylib` into `/Users/domenico/usd-261029` (keep patch tracked
  under `patches/`), or stage a build with hooks; plugin remains out-of-tree.
- Exact `HdgiMetal` native import API shape for H6; CPU upload path must land
  first so prototype is not blocked on backend extension.
- Host time context binding in stock `usdview` (Python plugin has no direct
  `HdStResourceRegistry` pointer): use a small host hook or plugin C++ API to
  set scheduler target context; deterministic C++/headless tests first.
