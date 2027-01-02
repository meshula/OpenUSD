# Facts

## f-dyntex-frame-requirements
- category: architecture
- tags: dyntex,requirements
- about: t-frame-requirements

Frame requirements normalized as DYN-REQ-001..022 and scenario matrix S1..S16 in docs/requirements-matrix.md. Contract requires session-scoped source keys/providers, explicit media target+validity, exact offline vs stale-allowed live mode, readiness state machine, monotonic generation commit invalidation (no always-dirty), coherent multi-plane frame leases, zero-copy native payloads with GPU completion/fence and deferred release, advisory latency/preroll/lookahead/cache/proxy hints, non-blocking render path, multi-view/multi-use isolation, diagnostics, and stock-compatible generic hooks.

## f-dyntex-fork-inventory
- category: architecture
- tags: dyntex,fork,inventory
- about: t-frame-fork-inventory

Fork inventory docs/fork-inventory.md: committed hdStVideoTexture (~5k LOC plugin) decode/upload logic reusable behind file-video provider; fork core hdSt additions are subtextureIdentifierRegistry/materialNetwork dispatch, IsAlwaysDirty, video glslfx/package, cameraFramingRegistry, all classified as generic hook area or reject/replace; hgiMetal external IOSurface/MTLTexture wrappers are prototype for zero-copy backend capability; committed hdsi/engine start/end sceneGlobals additions optional (currentFrame already stock 0.27.2); uncommitted worktree backplate changes (~1,600+ LOC hdsi/depth decode/schema default) are big-picture multi-plane consumer/upstream, not foundation; unrelated fork edits excluded.

## f-dyntex-hdst-baseline
- category: integration
- tags: dyntex,hdst,baseline
- about: t-frame-hdst-baseline

Stock 0.27.2 hdSt baseline docs/hdst-baseline-map.md: material network only dispatches internal static subtexture ids from file asset/string, but accepts explicit VtValue(HdStTextureIdentifier) parameters; HdSt_TextureObjectRegistry::Commit processes only dirty file paths/textures plus fork-added always-dirty; HdStDynamicUvTextureImplementation has Load/Commit/IsValid with CPU HdStTextureCpuData->Hgi::CreateTexture upload and no readiness/time/fence/lease/native-handle import; dirty paths are new allocation, MarkTextureObjectDirty/FilePathDirty, handle dirty; Hgi has CreateTexture(desc) with initialData and GetRawResource only, no external texture import or semaphore/fence API; stock HgiMetal lacks CreateTextureFromIOSurface/ExternalTexture; stock sceneGlobals.currentFrame available from UsdImagingGLEngine, start/end range not populated by HdsiSceneGlobalsSceneIndex.

## f-dyntex-stock-explicit-texture-id-route
- category: integration
- tags: dyntex,hdst,hook
- about: t-frame-hdst-baseline

Stock HdStMaterialNetwork::_MakeMaterialParamsForTexture already accepts a VtValue holding an explicitly constructed HdStTextureIdentifier (including custom HdStDynamicUvSubtextureIdentifier subclasses) as a material node file parameter. This offers a potential plugin/scene-index injection point without modifying materialNetwork.cpp, but still requires a mechanism for per-target-time updates/readiness generation and a way to mark/re-commit dynamic textures safely; missing lifecycle/readiness remains the main stock hook need.
