# Stock OpenUSD 0.27.2 hdSt baseline map

Task: `t-frame-hdst-baseline`. Source: copied `pxr/imaging/hdSt` from
`/Users/domenico/lab/USD` commit `8cf766887` (OpenUSD 0.27.2); installed headers
under `/Users/domenico/usd-261029/include/pxr/imaging/{hdSt,hgi,hgiMetal}`.

## 1. Texture lifecycle in stock hdSt

### 1.1 Material-network resolve/sync (scene -> texture identifier)

Path: `HdStRenderDelegate::Sync` -> `HdStMaterial::Sync` ->
`HdStMaterialNetwork::ProcessMaterialNetwork` -> texture descriptors.

- `materialNetwork.cpp`: `_MakeMaterialParamsForTexture` resolves a texture
  node's `file` parameter when it is `std::string` or `SdfAssetPath`
  (`_ResolveAssetPath`, `materialNetwork.cpp:507`) into an
  `HdStTextureIdentifier` using `_GetSubtextureIdentifier`
  (`materialNetwork.cpp:567`, called at ~761).
- Stock `_GetSubtextureIdentifier` only constructs in-tree static identifiers:
  `HdStAssetUvSubtextureIdentifier` for UV, `HdStUdimSubtextureIdentifier` for
  UDIM, `HdStPtexSubtextureIdentifier` for Ptex. There is **no plugin dispatch**
  for a file extension/URI (this is where fork adds
  `HdStSubtextureIdentifierRegistry::New`).
- Existing extension point: if the `file` parameter's `VtValue` already holds
  an `HdStTextureIdentifier` (`materialNetwork.cpp` around lines 730-746),
  hdSt accepts it directly: "Clients can explicitly give an
  HdStTextureIdentifier ... can subclass from
  `HdStDynamicUvSubtextureIdentifier` and `HdStDynamicUvTextureImplementation`
  to implement their own texture loading and commit."
  - Implication: a scene-index/material data-source hook or custom host could
    inject a prebuilt `HdStTextureIdentifier` with a custom dynamic subtexture
    identifier without modifying `materialNetwork.cpp`; the stock material
    network already understands it.
  - Gap remains: who creates/updates the identifier per target time, and how
    Storm is told to re-commit a dynamic texture when its content generation
    changes without per-frame always-dirty.
- `HdStMaterial::_ProcessTextureDescriptors`
  (`material.cpp:100` region) allocates a `HdStTextureHandle` for each
  descriptor via `HdStResourceRegistry::AllocateTextureHandle`.
  - Batching note in stock `material.cpp`: first sync hashes by asset path;
    subsequent sync hashes by material/prim path specifically to avoid
    rebatching dynamic textures every frame. Dynamic texture handles are
    expected to be dynamic/long-lived.
- `HdStMaterialNetwork` also exposes `TextureDescriptorVector`, material params,
  and source glslfx; no awareness of readiness, generations, fences, or
  per-source time.

### 1.2 Allocation and identity

- `HdStTextureIdentifier` (`textureIdentifier.h`) has value semantics:
  file path token + polymorphic `HdStSubtextureIdentifier` + fallback
  `VtValue`/`defaultToFallback`; supports copy/move, equality and hash
  (`hash_value`).
- `HdStSubtextureIdentifier` (`subtextureIdentifier.h`):
  - public plugin-subclassable base with `Clone()` and protected `_Hash()`;
  - `HdStAssetUvSubtextureIdentifier` (flip/premultiply/color space);
    `HdStFieldBaseSubtextureIdentifier`, `HdStPtex...`, `HdStUdim...`;
  - `HdStDynamicUvSubtextureIdentifier`: base for custom dynamic UV texture
    identifiers; virtual `GetTextureImplementation()`;
  - no `IsAlwaysDirty`/readiness/generation/time hooks.

### 1.3 Texture object creation and CPU/GPU API

- `HdSt_TextureHandleRegistry::AllocateTextureHandle`
  (`textureHandleRegistry.cpp:145`): calls
  `HdSt_TextureObjectRegistry::AllocateTextureObject`, wraps object in
  `HdStTextureHandle` with sampler params/memory/shader, records
  `_dirtyHandles`/`_dirtyTextures`.
- `HdSt_TextureObjectRegistry::_MakeTextureObject`
  (`textureObjectRegistry.cpp:48`):
  - UV + subtype `HdStDynamicUvSubtextureIdentifier` -> allocates
    `HdStDynamicUvTextureObject`;
  - other UV -> `HdStAssetUvTextureObject`;
  - plus field/Ptex/Udim/cubemap paths.
  - First allocation pushes object onto `_dirtyTextures` and indexes in
    `_filePathToTextureObjects`.
- `HdStDynamicUvTextureObject` (`dynamicUvTextureObject.{h,cpp}`):
  - holds no GPU resource logic of its own; delegates `_Load()`/`_Commit()` to
    the implementation returned by `HdStDynamicUvSubtextureIdentifier::
    GetTextureImplementation()`; `IsValid()` delegates `impl->IsValid(this)`.
  - public helpers for implementations:
    `CreateTexture(const HgiTextureDesc&)`,
    `GenerateMipmaps()`, `DestroyTexture()`, `SetWrapParameters(...)`,
    `SetCpuData(std::unique_ptr<HdStTextureCpuData>&&)`, `GetCpuData()`.
  - no method to adopt/import an existing native texture handle or register a
    completion fence; GPU creation goes through `_CreateTexture` ->
    `Hgi::CreateTexture(HgiTextureDesc)`.
- `HdStDynamicUvTextureImplementation`
  (`dynamicUvTextureImplementation.h`):
  - `Load(HdStDynamicUvTextureObject*)` (thread-safe, decode/load phase),
  - `Commit(HdStDynamicUvTextureObject*)` (single-threaded commit),
  - `IsValid(const HdStDynamicUvTextureObject*)` (consulted by material/fallback).
  - This is the existing public extension point used by
    `testenv/testHdStDynamicUvTexture.cpp` (custom subclass + CPU
    `HdStTextureCpuData` upload in Commit).

### 1.4 Commit ordering and dirtying

- `HdStRenderDelegate::CommitResources` (`renderDelegate.cpp:589`):
  1. `_ApplyTextureSettings()`,
  2. `_resourceRegistry->Commit()` -> `HdStResourceRegistry::_Commit()`
     (`resourceRegistry.cpp`) -> `_CommitTextures()` ->
     `HdSt_TextureHandleRegistry::Commit()`,
  3. conditional `_resourceRegistry->GarbageCollect()`,
  4. dispatch-buffer GC and draw-item GC.
- `HdSt_TextureHandleRegistry::Commit()` (`textureHandleRegistry.cpp:390`
  region):
  - `GarbageCollect()` first (handle map GC, recompute target memory via
    `_ComputeMemoryRequest` -> `HdStTextureObject::SetTargetMemory`, which
    calls `MarkTextureObjectDirty` when changed; then possibly texture object
    GC),
  - `_Commit()`: calls `HdSt_TextureObjectRegistry::Commit()`, computes
    committed texture set, gathers dirty handles (`_dirtyHandles` +
    handles of committed textures), calls `ReallocateSamplerIfNecessary()`,
    returns affected shaders so `HdStShaderCode::AddResourcesFromTextures`
    can refresh bindless/sampler metadata; clears dirty handle/shader lists;
  - sampler GC last.
- `HdSt_TextureObjectRegistry::Commit()`
  (`textureObjectRegistry.cpp:221`):
  1. collect texture objects from `_dirtyFilePaths` via
     `_filePathToTextureObjects`,
  2. add `_dirtyTextures`,
  3. parallel `_Load()` over set (GIL release wrapper),
  4. serial `_Commit()` over set,
  5. clear dirty vectors, `_resourceRegistry->SubmitBlitWork()`.
  - There is **no traversal of all allocated textures** in stock Commit; only
    explicitly dirty ones are loaded/committed. Fork's `IsAlwaysDirty` adds such
    a full-registry loop.
- Dirtying entry points:
  - new texture allocation (`_dirtyTextures`),
  - `HdSt_TextureObjectRegistry::MarkTextureFilePathDirty(TfToken)` (mapped by
    path to texture objects),
  - `MarkTextureObjectDirty(weak_ptr)` (e.g. target memory changes),
  - `HdSt_TextureHandleRegistry::MarkDirty(texture/shader)` and
    `MarkSamplerGarbageCollectionNeeded`,
  - `HdStResourceRegistry` asset-changed notification path
    (`resourceRegistry.cpp:182` calls `MarkTextureFilePathDirty`).
- `HdStRenderDelegate::_ApplyTextureSettings` and resource registry set
  per-texture-type memory request; `HdStTextureObject::GetTargetMemory` used
  by asset/UDIM/dynamic implementations for reduced resolution.

### 1.5 Hgi / backend baseline (0.27.2)

- `Hgi::CreateTexture(HgiTextureDesc)` -> backend `_CreateTexture`; descriptor
  has usage, format, dimensions, mip maps, initialData pointer/byte size, etc.
  Creation is CPU-data or empty allocation; no external/native-handle adoption.
- `HgiTexture::GetRawResource()` returns backend raw handle as `uint64_t`
  (Metal `id<MTLTexture>`, GL name, Vulkan image, etc.) for inspection/interop,
  but there is no stock inverse API to wrap an existing external texture into
  `HgiTextureHandle`.
- Stock Hgi has no semaphore/fence/shared-event API; only
  `HgiSubmitWaitTypeNoWait`/`HgiSubmitWaitTypeWaitUntilCompleted` on
  `SubmitCmds`. Cross-API GPU completion needs new capability or backend
  extension.
- `HgiMetal` publicly exposes `id<MTLDevice> GetPrimaryDevice()` but stock
  0.27.2 has no `CreateTextureFromIOSurface`/`CreateTextureFromExternalTexture`
  or external `MTLTexture` constructor (those are fork additions).
- Format set (`hgi/types.h`): standard formats including UNorm8Vec4,
  Float16/Float32 Vec4, UInt16 etc.; no explicit NV12/YCbCr/biplanar
  `HgiFormat`. Native video handoff is naturally multi-plane separate texture
  handles (e.g. R8/RG8 planes) plus color-metadata/consumer conversion.
- Implication for zero-copy video/live camera: need (a) native/external texture
  import capability, (b) completion/semaphore/fence abstraction or explicit
  CPU fallback; otherwise stock only supports CPU upload through
  `HdStTextureCpuData`/`Hgi::CreateTexture`.

### 1.6 Scene time / context baseline

- Stock 0.27.2 `HdSceneGlobalsSchema` has `currentFrame`, `timeCodesPerSecond`,
  `startTimeCode`, `endTimeCode` fields; `UsdImagingGLEngine::PrepareBatch`
  already calls `_SetSceneGlobalsCurrentFrame(params.frame)`
  (`/Users/domenico/lab/USD/pxr/usdImaging/usdImagingGL/engine.cpp:529`) and
  `HdsiSceneGlobalsSceneIndex::SetCurrentFrame` fires a dirty notice only when
  value changes. Scene-index plugins can observe `currentFrame` out-of-box via
  `HdSceneGlobalsSchema::GetFromSceneIndex`.
- Stock `HdsiSceneGlobalsSceneIndex` does **not** expose start/end
  time-code fields from its data source and `UsdImagingGLEngine` does not call
  a stage metadata setter (fork adds ~60 lines in hdsi + ~30 in engine);
  `SetTimeCodesPerSecond` exists in stock hdsi.
- Global `currentFrame` is a single value, not per source/use/render-view
  timing; contract requires explicit per-session/source target context and
  treats stock sceneGlobals as at most a convenience adapter.

### 1.7 BackPlate/RGB path baseline reminder

Stock `HdSt_BackPlateSceneIndex` (`backPlateSceneIndexPlugin.cpp` registered
as `HdSceneIndexPlugin` for renderer GL) synthesizes a mesh/material network
with `UsdPrimvarReader_float2`, `UsdUVTexture` (`file` = BackPlate `image`
asset path), `DepthTexture`, and `UnlitSurface`. Storm then takes the normal
static UV texture path (`HdStAssetUvTextureObject` -> `HioImage::
OpenForReading`), which has no `.mov` reader/refresh/time semantics. A plugin
could inject an explicit `HdStTextureIdentifier` value via a scene-index
data-source rewrite (stock materialNetwork accepts that VtValue) rather than
adding an extension-only dispatch hook; still needs dynamic refresh/readiness
and zero-copy backend plumbing.

## 2. Stock extension points vs missing hooks

### Available now

| Capability | Stock API |
|---|---|
| Custom dynamic UV texture identifier/implementation | subclass `HdStDynamicUvSubtextureIdentifier` + `HdStDynamicUvTextureImplementation`; `HdStDynamicUvTextureObject` helpers |
| CPU upload to GPU | `HdStTextureCpuData` + `texture->CreateTexture(desc)` / `GenerateMipmaps()` |
| Explicit texture id in material parameter | `VtValue(HdStTextureIdentifier)` accepted by `_MakeMaterialParamsForTexture` |
| Dirty texture on demand | `HdSt_TextureObjectRegistry::MarkTextureObjectDirty/FilePathDirty`, `HdSt_TextureHandleRegistry::MarkDirty` (internal/public in hdSt; not exposed to arbitrary scene-index plugins) |
| Scene time observation | `HdSceneGlobalsSchema.currentFrame` set by stock `UsdImagingGLEngine` |
| Texture memory budget | per-handle memory request / per-type setting / `SetTargetMemory` |
| Bounds/proxy math | scene-index data sources (`HdXformSchema`, `HdExtentSchema`, material network) |

### Missing / needed additions (generic upstream candidates)

1. **Provider/source resolution in material network** (fork's
   `HdStSubtextureIdentifierRegistry`/hook is one shape): resolve asset
   path/URI/source key to texture identifier + dynamic implementation; must not
   be extension-only or video-specific.
2. **Streaming/readiness contract and lifecycle integration**: per-session
   source registry/scheduler; texture object tracks readiness/generation/last
   lease; commit only on generation change; subscribe/notify; hold/fallback
   policies; per-source target time context; no `IsAlwaysDirty`.
3. **Zero-copy GPU ingress + completion** in Hgi/HgiMetal: import external
   native texture/planes with lifetime/ownership/fence semantics; CPU fallback
   path uses existing dynamic texture CPU upload.
4. **Access/hook for dynamic re-dirty/commit**: either texture object polls
   scheduler at commit or a scheduler notification marks dirty; stock registry
   has `MarkTextureObjectDirty` but no safe public route from material/scene
   plugins; design must respect thread and commit phase rules.
5. **Per-view/source time signal**: stock sceneGlobals is one global value; host
   must supply scheduler target time(s) per render/session (or a controlled
   adapter), plus optional stage range if needed.
6. **Format/plane negotiation** for native YCbCr/multi-plane/depth payloads and
   consumer shader selection; no core video-specific shader required if provider
   uploads/converts or sampling path negotiates.

## 3. Practical prototype anchors in copied source

- `materialNetwork.cpp`: `_MakeMaterialParamsForTexture`, `_GetSubtextureIdentifier`,
  `TextureDescriptorVector`.
- `material.cpp`: `HdStMaterial::Sync`, `_ProcessTextureDescriptors`,
  `_GetTextureIdentifier`, texture batching/hash.
- `textureIdentifier.h`, `subtextureIdentifier.h`: identity/value semantics and
  custom dynamic base classes.
- `textureHandleRegistry.{h,cpp}`, `textureObjectRegistry.{h,cpp}`,
  `textureObject.{h,cpp}`, `dynamicUvTextureObject.{h,cpp}`: allocation, dirty,
  load/commit, GC, GPU handle lifecycle.
- `renderDelegate.cpp`, `resourceRegistry.cpp`: render commit order.
- `testenv/testHdStDynamicUvTexture.cpp`: working dynamic CPU-upload example;
  `testenv/testHdStTextureObjectRegistry.cpp`,
  `testenv/testHdStTextureHandleRegistry.cpp`, `testenv/testHdStTextureObjectFallback.cpp`:
  lifecycle/fallback baselines.
- `backPlateSceneIndexPlugin.cpp`: stock BackPlate material expansion.
- Installed `hgi/texture.h`, `hgi/hgi.h`, `hgi/enums.h`, `hgiMetal/hgi.h`,
  `hgiMetal/texture.h`: backend limits/extension targets.
