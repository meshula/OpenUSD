# hdSt wiring implementation

Task: `t-proto-hdst-wiring`.

## Generic hdSt hooks (patched into copied hdSt and live OpenUSD build)

Patch file: `patches/hdst-dynamic-texture-hooks.patch` (~360 lines). Applied to:

- live source `/Users/domenico/lab/USD/pxr/imaging/hdSt` (repo currently shows
  these tracked modifications plus new `dynamicTextureResolver.h`),
- rebuilt `hdSt` target in `/Users/domenico/usd-261029/build/USD`,
- installed `~/usd-261029/lib/libusd_hdSt.dylib` and changed public headers
  `dynamicTextureResolver.h`, `dynamicUvTextureImplementation.h`,
  `dynamicUvTextureObject.h`, `resourceRegistry.h` under
  `~/usd-261029/include/pxr/imaging/hdSt/`.
- Original stock library backed up at
  `build/backup/libusd_hdSt.stock.dylib`.

Hooks:

1. **H1 resolver hook** — `pxr/imaging/hdSt/dynamicTextureResolver.h`:
   `HdStDynamicTextureResolver` with `PrepareFrame()` and
   `ResolveTextureIdentifier(filePath, fallback, outId)`. Stored session-scoped
   on `HdStResourceRegistry` via `SetDynamicTextureResolver` /
   `GetDynamicTextureResolver`.
2. **H2 material-network resolution** — `HdStMaterialNetwork::
   _MakeMaterialParamsForTexture` now receives `HdStResourceRegistry*` through
   its helper chain and, after resolving `file` string/`SdfAssetPath` to a path
   and before stock static Udim/Ptex/UV dispatch, asks the resolver. Claimed
   paths use the returned `HdStTextureIdentifier` (dynamic subtexture id);
   declined paths fall through unchanged. Explicit `VtValue(
   HdStTextureIdentifier)` path still works.
3. **H3 dynamic texture lifecycle** — `HdStDynamicUvTextureImplementation`
   gains default `PollForUpdate(HdStDynamicUvTextureObject*)` (false) and
   `OnTextureObjectDestroyed(...)`; `HdSt_TextureObjectRegistry::Commit` polls
   registered dynamic UV textures and adds only those whose implementation
   returns true (no unconditional always-dirty). Destructor calls
   `OnTextureObjectDestroyed`.
4. **H4 texture-object accessors** — `HdStDynamicUvTextureObject::
   GetResourceRegistry()` / `GetHgi()` public getters for backend adapters.
5. **H5 commit-time resolver tick** — `HdStRenderDelegate::CommitResources`
   calls `resolver->PrepareFrame()` before `_resourceRegistry->Commit()`.

Build note: out-of-tree consumers must define the same USD feature macros as
the installed `hdSt` build (`PXR_GL_SUPPORT_ENABLED`,
`PXR_MATERIALX_SUPPORT_ENABLED`, `PXR_METAL_SUPPORT_ENABLED`,
`PXR_OIIO_PLUGIN_ENABLED`) so header class layouts (e.g.
`HdStResourceRegistry`) match the library ABI. Added to plugin/tests in
`CMakeLists.txt`.

## Plugin bridge implementation

Header: `include/usdDynamicTextures/HdStSession.h`
Source: `src/plugin/HdStDynamicTextureAdapter.cpp`

- **`HdDynamicTextureSession`** — owns session-scoped
  `DynamicTextureRegistry` + `DynamicTextureScheduler`; exposes
  `GetRegistry()`, `GetScheduler()`, `SetFrameContext()/GetFrameContext()`,
  and `GetResolver()` returning a `HdStDynamicTextureResolver` adapter.
  `CreateHdDynamicTextureSession()` convenience factory. Host/project runtime
  sets per-source/target frame context (`FrameContext`); no global singleton.
- **Resolver adapter** — parses source file paths of the form
  `provider://resource?key=value&...` (numeric query values become double
  `VtValue`; strings otherwise). It resolves a `DynamicTextureSource` from the
  session registry, registers one scheduler consumer per source/file path
  (required Color plane), caches bindings per file path, and returns an
  `HdStTextureIdentifier` carrying a custom
  `HdDynamicTextureSubtextureIdentifier` (stable hash based on binding/path;
  Clone shares binding; `GetTextureImplementation()` returns singleton
  implementation). Unknown/unclaimed paths return false so stock static
  textures are untouched.
- **Dynamic identifier/implementation** —
  - `PollForUpdate`: calls scheduler `TryCommit(handle)`. `BindNewLease`
    stages the shared `FrameLease`/generation and returns true; `ShowFallback`
    /`Failed` stages fallback and returns true; `NoChange`/`HoldPrevious`
    return false. This realizes readiness/generation-driven commits without
    `IsAlwaysDirty`.
  - `Load` (parallel): consumes staged Color CPU payload, maps plane format to
    `HgiTextureDesc` (UNorm8 1/2/4 channel, Float16/32 Vec4), creates
    `HdStTextureCpuData` subclass keeping the provider owner/pixels alive until
    upload. GPU zero-copy payloads are not imported yet (owned by video/Hgi
    backend task; CPU prototype only).
  - `Commit` (serial): destroys old texture, creates Hgi texture from staged
    CPU descriptor (or 1x1 black fallback for fallback/empty/failed), records
    committed lease/generation or fallback state, clears staged state, and
    calls scheduler `NotifyLeaseComplete(handle)` for prototype CPU upload
    completion (retiring prior lease). GPU leases must later gate this on
    actual completion fence.
  - `OnTextureObjectDestroyed`: unregisters scheduler consumer (releases
    committed/retiring leases), clears staged/committed refs, removes binding
    from session map.
- **Material path integration** — `HdStMaterialNetwork` calls resolver during
  material sync; `HdStResourceRegistry` owns resolver; `CommitResources`
  calls `PrepareFrame`; texture object commit polls dynamic objects. A scene
  using a `UsdUVTexture` whose file input is e.g.
  `proc-timecode://clock?fps=24&scale=1&padding=1&width=88&height=8`
  resolves through this path with no schema changes.

## Verification

`src/contract/HdStWiringSmokeTests.cpp` (`dyntex_hdst_wiring_smoke`, linked
against patched `hdSt` + plugin) validates:

- H1 setter/getter on `HdStResourceRegistry`;
- resolver declines unknown path, claims synthetic timecode path, custom
  dynamic subtexture id/implementation present;
- H3/H4/H5 commit lifecycle through `HdSt_TextureHandleRegistry` with default
  Hgi/Metal object: first commit creates Hgi texture 88x8 and binds generation 1
  (1 lease outstanding); same target/generation second commit does not
  rebind; advancing one frame binds generation 2 and retires old lease
  (outstanding stays 1); destroying texture object invokes
  `OnTextureObjectDestroyed` and releases all leases (outstanding 0); no Tf
  errors;
- H2 material-network path: constructs `HdMaterialNetworkMap` with
  `UsdUVTexture` (`file=proc-timecode://...`) -> `UsdPreviewSurface`, runs
  `HdStMaterialNetwork::ProcessMaterialNetwork`, and verifies the texture
  descriptor carries our dynamic subtexture identifier and stays UV type.

`./scripts/build.sh` passes 6/6 CTests; `scripts/deploy.sh --check` updated
(deploys plugin lib/resources + `include/usdDynamicTextures` headers; passes
Plug probe). Deployed plugin in live prefix is current.

## Limitations / next work

- GPU zero-copy payload import is now implemented in the plugin video bridge
  (`HdStVideoTextureBridge.mm`) using the local H6 HgiMetal IOSurface patch;
  completion uses synchronous `WaitUntilCompleted` in the prototype. See
  `docs/video-storm-integration.md`.
- Host time context is explicit C++ API on `HdDynamicTextureSession`; wiring
  into stock `usdview` (setting context from project runtime/scene time)
  remains host integration work; no global stage-frame fallback used.
- Fallback black exists to exercise fallback commits; bindless shader handle
  refresh follows stock dynamic texture/material flow; rendered usdview proof
  belongs to later tests/proof tasks.
- Live OpenUSD source repo `/Users/domenico/lab/USD` is currently patched with
  these hooks (tracked via patch file); restore stock from git or apply patch
  when rebuilding.
