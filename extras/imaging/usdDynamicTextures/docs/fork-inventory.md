# Fork inventory vs stock OpenUSD 0.27.2 hdSt

Task: `t-frame-fork-inventory`. Baseline: copied stock OpenUSD 0.27.2 hdSt under
`pxr/imaging/hdSt` (source `/Users/domenico/lab/USD` commit `8cf766887`).
Fork reference: `/Users/domenico/lab/crucible/usd-video/OpenUSD`, branch
`video-texturedBackPlate` at `1fcb36108` (`v26.11-alpha-34-g1fcb36108`, CMake
version 0.26.11) plus uncommitted backplate worktree changes.

## 1. Disposition buckets

- **Contract foundation**: generic machinery the idealized dynamic texture
  contract should own.
- **Provider/plugin reuse**: codec/decoder or plugin-side code reusable behind
  the contract.
- **Consumer/big-picture**: useful behavior that belongs to a consumer layer or
  multi-plane provider rather than core dynamic texture plumbing.
- **Reject/replace**: fork design choice explicitly superseded by the contract.
- **Out of scope**: unrelated fork changes not needed for this exploration.

## 2. Committed fork plugin (`pxr/imaging/plugin/hdStVideoTexture`)

Total committed plugin-related source is ~5,000+ lines (plus tests/tools).

| Fork component | Files (approx) | Behavior | Disposition |
|---|---|---|---|
| Video decode core | `videoDecodeSession.{h,mm}` (~1,680 lines) | AVFoundation/VideoToolbox decode, exact playhead/sequential decode, exact cold-frame API, ProRes reduced-resolution mip chain, HEVC/H.264 paths, alpha passthrough/refusal, color transfer/YCbCr matrix detection, hysteresis deadband, session usability/leak fixes | **Provider reuse**: port behind file-video provider; extract timing/format/alpha capability metadata into capabilities/hints; keep decode session internal to provider |
| Video texture impl | `videoTexture.{h,mm}` (~2,060 lines) | `HdStVideoSubtextureIdentifier` (constant identity, `IsAlwaysDirty()` true), `HdStVideoTextureImplementation` Load/Commit/IsValid, `HdSt_VideoPlaybackRegistry` global stage frame/time/session map, playback params/modeled on `UsdMediaSpatialAudio`, effective-time conversion, zero-copy Metal/CVMetalTextureCache upload, YCbCr→RGBA compute shader dispatch, fallback black texture, screen-space auto-resolution via target memory | **Decode/upload ideas reusable; registry, always-dirty, timing policy and package-core shader rejected/replaced**. New streaming texture object/source + readiness/generation/scheduler + lease/fence design replaces global registry and always-dirty |
| Playback scene-index plugin | `playbackSceneIndexPlugin.{h,cpp}` (~220 lines) | Pure passthrough `HdSceneIndexPlugin` observing `HdSceneGlobalsSchema.currentFrame`/stage range locators and forwarding to global registry; calls session GC every frame | **Replace**: optional stock-currentFrame time-adapter may remain as host adapter, but contract time is explicit per source/use/session; no global registry |
| Bounds scene-index plugin + registry | `boundsSceneIndexPlugin.{h,cpp}` (~465 lines), `boundingSphere.{h,cpp}` (~120), `projectedSize.{h,cpp}` (~285), `videoTextureBoundsRegistry.{h,cpp}` (~155) | Walks scene-index material networks to find plugin-backed texture paths, computes world bounding sphere and projected pixel diameter, forwards to global bounds registry used by auto-resolution | **Big-picture consumer/hint**: reuse math/observer idea as proxy/LOD/view hint input to scheduler; remove global per-file registry assumption and dependency on core fork `HdStSubtextureIdentifierRegistry` |
| Tools/tests | `tools/exactFrameTool.mm`, `testenv/*` (~1,800+ lines), `CMakeLists.txt`, `plugInfo.json` | Standalone exact-frame extraction tools; projected size/bounding sphere/hysteresis/decode test materials; plugin registration with `subtextureFileTypes`/`loadWithRenderer` | **Reuse scenarios/tools selectively**; don't carry build files/plugin metadata unchanged |
| Plugin `plugInfo.json` | ~32 lines | Registers `HdStVideoSubtextureIdentifier` (subtextureFileTypes mov/mp4/m4v), playback and bounds scene-index plugins | **Rework**: new package/plugin registry/replace extension dispatch with source/provider contract |

Notes:
- `videoDecodeSession` contains useful hard-won provider facts (codec/alpha
  limitations, keyframe/seek behavior, reduced-resolution constraints,
  session usability, transfer/matrix metadata) that should inform capabilities
  and latency/preroll hints rather than leak into core.
- The fork's `SetCurrentTime(filePath, seconds)` tier in the global registry
  is per-file only (not per prim/use), and depth uses `HdSceneGlobalsSchema`
  directly, bypassing it.

## 3. Committed fork core changes

### `hdSt` (plugin infrastructure + video-specific pieces)

| Fork change | Location / size | Disposition |
|---|---|---|
| `HdStSubtextureIdentifierRegistry` + `HdStSubtextureIdentifierFactory*` | new `subtextureIdentifierRegistry.{h,cpp}` (~228 lines), CMake, `materialNetwork.cpp` hook (~58 lines diff), `subtextureIdentifier.cpp` TfType (~15) | **Generic concept useful, contract replaces**: provider registry should resolve sources by URI/scheme/explicit key, not only file extension; material-network integration is a required stock hook area. Fork implementation is a reference, not final API |
| `HdStSubtextureIdentifier::IsAlwaysDirty()` + loop in `HdSt_TextureObjectRegistry::Commit` | `subtextureIdentifier.h` (+18), `textureObjectRegistry.cpp` (+14) | **Reject/replace**: contract replaces unconditional per-commit pass with readiness/generation state and targeted notifications/fallback. No always-dirty flag |
| `shaders/videoTexture.glslfx` + `HdStPackageVideoTextureShader` | `hdSt/shaders/videoTexture.glslfx` (~345), `package.{h,cpp}` (+10), CMake | **Provider/consumer format handling**: contract may allow native YCbCr/multi-plane payloads or provider-converted RGBA; video-specific shader need not live in core hdSt |
| `HdSt_CameraFramingRegistry` + hdx `PrepareCamera` hook | new `cameraFramingRegistry.{h,cpp}` (~146), `hdx/renderSetupTask.cpp` (~30 diff), CMake | **Big-picture hint**: replaces global last-camera state with per-view/view hint into scheduler; optional/droppable for streaming baseline |
| Debug code / tests | `debugCodes.h`, `testHdStVideoTexture.cpp` (~919 lines), CMake test target | **Scenario reference**; don't carry as core |

### `hgiMetal` (committed)

| Fork change | Size | Disposition |
|---|---|---|
| `HgiMetal::CreateTextureFromIOSurface` / `CreateTextureFromExternalTexture`, `HgiMetalTexture` constructors | `hgi.{h,mm}` (+73), `texture.{h,mm}` (+94), CMake, test (~207) | **Backend capability needed for zero-copy**: contract should express external/native GPU surfaces + completion/fence ownership; fork's specific wrapper API is a prototype of the missing stock Hgi capability. CPU upload fallback remains possible |

### `hdsi` + `usdImagingGL` (committed)

| Fork change | Size | Disposition |
|---|---|---|
| `HdsiSceneGlobalsSceneIndex::SetStartTimeCode/SetEndTimeCode` and schema data source fields | `sceneGlobalsSceneIndex.{h,cpp}` (~60 diff) | **Optional upstream small patch**: stock 0.27.2 already exposes `currentFrame` and `timeCodesPerSecond` via sceneGlobals; only stage range is missing. Contract prefers explicit host/runtime timing; stage range can be host-provided or upstreamed later |
| `UsdImagingGLEngine::_SetSceneGlobalsStageMetadata` and `PrepareBatch` call | `engine.cpp` (+31), `engine.h` (+3) | **Optional upstream small patch**: populates start/end/tcps metadata for scene-index plugins; not needed if host supplies explicit offers |

## 4. Uncommitted worktree backplate/alpha/depth changes (`video-texturedBackPlate`)

These are local modifications on top of `1fcb36108` (not committed):

| Worktree change | Size | Behavior | Disposition |
|---|---|---|---|
| `hdsi/backPlateSceneIndex.cpp` rewrite/extension | ~769 lines diff (+715/-54) | Generalizes BackPlate material/mesh building: separate `alpha:image` matte node feeding opacity, `depth:image` 32×32 vertex grid, static depth field via `HioImage`, `depth:image` video depth via `HdsiBackPlateVideoDepthSamplerRegistry`, `_GetCurrentStageFrame` reads `HdSceneGlobalsSchema.currentFrame` directly, dirtiness on currentFrame changes, color grading/depth params | **Big-picture multi-plane consumer**: not foundation for RGB streaming; BackPlate alpha/depth should become consumer of coherent multi-plane leases; upstream or project plugin decision later |
| `hdsi/backPlateVideoDepthSamplerRegistry.{h,cpp}` | ~198 lines | Process-wide extension registry mapping file extensions to `HdsiBackPlateVideoDepthSampler` interface (`Sample(u,v,stageFrame)`), cached per path | **Replace in big-picture**: provider/plane registry in contract; per-path cache/global time rejected |
| `hdStVideoTexture/videoDepthDecodeSession.{h,mm}` + `backPlateDepthSamplerRegistration.mm` + `tools/exactDepthFrameTool.mm` | ~1,429 lines | Apple Cinematic disparity/depth decode, DVPCam synthetic depth fallback, disparity→depth reciprocal conversion, provider registration; callback samples depth by `stageFrame / frameRate` | **Provider reuse**: depth is a `PlaneRole::Depth` payload/provider on contract; readiness/preroll coordinated with color plane |
| `usdGeom/schema.usda`, `generatedSchema.usda`, `backPlateAPI.h` | ~122 lines diff | BackPlateAPI doc updates and `depth:normalizingFactor` default changed 1.0 → 0.1 | **Out of core baseline**: schema/default change cannot be plugin-side; project/content should author explicit values; docs could be upstreamed separately |
| `plugin/hdStVideoTexture/CMakeLists.txt` | ~114 diff | Adds depth decode sources, Cinematic framework conditional linking | Follow new plugin/provider packaging |

Also present in worktree but from earlier exploration/docs:
- `TIMECODE_SYNC.md`, `BACKPLATE_VIDEO_DEPTH.md` documentation;
- `test_scenes/`, `BackPlateExamples/` sample material outside OpenUSD tree;
- untracked Python cache/build artifacts.

## 5. Unrelated fork edits (out of scope for contract)

`v26.11.0..HEAD` includes other changes not needed for dynamic textures:
`ts/spline` tweaks, `hdxPickTarget` test changes, `hioOiio`/`sdrOsl`
CMake tweaks, `usdMedia`/`usdLux`/`usdUI` docs/schema user docs, `hdPrman`
renderParam, `hioOpenEXR` etc. These should not be imported.

## 6. Key reuse decisions and gaps

1. **Keep** decoder codec/format logic and exact-frame test scenarios behind a
   file-video provider; keep projected-size/bounds math as hint utilities.
2. **Replace** global registry/singletons, per-file timing override,
   `IsAlwaysDirty`, and extension-only dispatch with session-scoped source
   registry, explicit acquire/readiness/generation, and multi-plane leases.
3. **Do not import** core hdsi backplate rewrite or `BackPlateAPI` schema
   default change into the foundation; revisit as big-picture consumer after
   multi-plane contract exists.
4. **Stock baseline gap list** is confirmed: material-network provider
   dispatch, dynamic texture readiness/invalidation, external GPU handle and
   completion/fence support (Hgi/HgiMetal), and per-source target time context.
   `HdSceneGlobalsSchema.currentFrame` itself is already stock 0.27.2.
5. **Tests/reference scenarios** worth adapting: dynamic UV texture CPU test,
   video decode/hysteresis/projected-size tests, fork render scenes (RGB
   `BackPlateAPI.image`, `UsdUVTexture` video, scrub/preroll, reduced-res).
