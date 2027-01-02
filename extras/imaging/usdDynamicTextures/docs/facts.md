# Facts

## f-dyntex-baseline
- category: architecture
- tags: dyntex,baseline,openusd
- about: p-dyntex

Copied `pxr/imaging/hdSt` from stock OpenUSD 0.27.2 (`/Users/domenico/lab/USD`, commit `8cf766887`) into `~/lab/crucible/usd-dynamic-textures` as the working baseline. The fork at `/Users/domenico/lab/crucible/usd-video/OpenUSD` is reference evidence, not a build dependency.

## f-dyntex-scope
- category: architecture
- tags: dyntex,scope
- about: p-dyntex

Dynamic texture contract targets hardware video decode with zero-copy GPU surfaces, procedural texture generators, live camera inputs, and coherent multi-plane sources (color/alpha/depth). Goal is a stock-OpenUSD-compatible Storm/HdSt contract suitable for arms-length plugins.

## f-dyntex-readiness-not-alwaysdirty
- category: architecture
- tags: dyntex,readiness,hdst
- about: p-dyntex

Reject `HdStSubtextureIdentifier::IsAlwaysDirty()` as the contract: replace unconditional per-commit texture refresh with explicit Readiness state and monotonic content generation; Storm commits/recommits only when the visible generation changes or a critical fallback/readiness transition occurs.

## f-dyntex-zero-copy-lease
- category: architecture
- tags: dyntex,zero-copy,hgi
- about: p-dyntex

Dynamic texture payloads use lease-based zero-copy GPU handles/planes with explicit producer completion fences/semaphores; renderer releases lease only after its GPU work using the resource completes. Contract includes native plane formats/color metadata and CPU fallback negotiation.

## f-dyntex-hints
- category: architecture
- tags: dyntex,preroll,latency
- about: p-dyntex

Latency (min/typical/max), seek latency, preroll seconds/frames, lookahead, keyframe interval, cache/in-flight byte budgets, and proxy/resolution preferences are advisory scheduling hints only; Readiness/validRange is truth and hints never gate correctness.

## f-dyntex-session-scoped
- category: rejection
- tags: dyntex,state
- about: p-dyntex

Rejected process-global registries/singletons keyed only by file path (fork `HdSt_VideoPlaybackRegistry` pattern) for the new contract: sources, schedulers and time context belong to a render session and support multiple views/stages and multiple uses of the same source at different target times.

## f-dyntex-fork-backplate-finding
- category: integration
- tags: dyntex,fork,backplate
- about: p-dyntex

Stock BackPlateAPI takes asset paths; HdSt_BackPlateSceneIndex expands image/alpha/depth into a trivial material network (UsdPrimvarReader_float2/UsdUVTexture/UnlitSurface) and Storm's static texture path ends at HdStAssetUvTextureObject -> Hio. For plain RGB BackPlateAPI.image video, no hdsi backplate changes are needed; fork backplate hdsi edits are mainly alpha/depth. Fork intercepts before Hio via hdSt subtexture identifier registry and dynamic texture object.

## f-dyntex-stock-time-and-hooks
- category: integration
- tags: dyntex,openusd,hooks
- about: p-dyntex

Stock OpenUSD 0.27.2 already exposes HdSceneGlobalsSchema.currentFrame populated by UsdImagingGLEngine::PrepareBatch (no core fork needed for stage time observation). Generic hdSt hooks still missing in stock 0.27.2: material-network provider/subtexture dispatch for dynamic textures and a dynamic texture refresh/readiness contract; both are candidates for small upstream contributions.

## f-dyntex-multplane-bigpicture
- category: architecture
- tags: dyntex,multplane,backplate,depth
- about: p-dyntex

Fork depth/alpha features should land as multi-plane dynamic sources: color/alpha/depth are PlaneRole payloads sharing frameTime/validRange/generation in coherent leases; composite sources synchronize per-plane readiness/preroll; BackPlateAPI becomes a readiness-aware consumer rather than a core hdsi rewrite; native video depth decode is just a depth-plane provider.
