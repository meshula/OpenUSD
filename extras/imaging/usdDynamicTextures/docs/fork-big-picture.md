# Fork big picture mapped onto the idealized contract

Reference fork: `/Users/domenico/lab/crucible/usd-video/OpenUSD` (OpenUSD ~0.26.11 with
video/backplate work). This note records how the fork's pieces would be re-expressed on
the dynamic texture contract so we can go beyond RGB video later.

## 1. Fork mechanisms -> contract concepts

| Fork mechanism | Current shape | Contract landing zone |
|---|---|---|
| `HdSt_VideoPlaybackRegistry` | Process-global stage frame, stage range, per-file override, decode sessions | Session-scoped source/scheduler; explicit `AcquireRequest(target, acceptableRange)`; no global stage-frame convention |
| `HdSt_VideoPlaybackParams` (start/end/mediaOffset/playbackMode on UV node) | Media timing policy parsed from shader parameters | Caller/runtime maps USD `MediaAPI`/Clock/Sequence timing to media time requests; source declares timebase/seekability; no renderer-side playbackMode duplication |
| `HdStVideoSubtextureIdentifier` | Video-specific dynamic subtexture id with playback params + color space | Generic streaming/dynamic texture identifier referencing a source key/use key + plane mask + sampling options |
| `HdStVideoTextureImplementation` | Load decodes current time, Commit uploads YCbCr via custom compute shader | Provider returns `FrameLease` with zero-copy native plane handles + completion fence; Storm owns conversion/sampling; readiness-driven generation commits |
| `IsAlwaysDirty()` + texture registry loop | Re-commit every texture every frame | `DynamicTextureState` tracks committed `generation` + `Readiness`; no commit on unchanged target/generation; readiness transitions drive targeted invalidation/fallback |
| Playback scene-index plugin | Observes `HdSceneGlobals.currentFrame` and pushes global time | Optional time-adapter feeding scheduler target time; project runtime may instead push evaluated media time per source/use |
| `HdSt_VideoTextureBoundsRegistry` + bounds scene-index plugin | Computes prim world bounds to estimate projected pixel size | Keep as consumer-side view-dependent **proxy/LOD hint**; encode desired resolution/index into request/hints |
| `HdSt_CameraFramingRegistry` + hdx hook | Global most-recent camera/viewport | Per-render/context view hint passed to scheduler; no global “last camera” for multi-view |
| `HdStPackageVideoTextureShader` + `videoTexture.glslfx` | YCbCr->RGBA / unpremultiply compute shader | Contract supports native multi-plane payloads (NV12/P010/etc.) or producer-converted RGBA; Storm sampling path negotiates format; no video-only shader in core hdSt |
| `hgiMetal` external IOSurface/MTLTexture wrappers | Zero-copy wrap for CVPixelBuffer | Backend completion/native-handle extension in contract; CPU fallback path optional |
| `videoDecodeSession.{h,mm}` | AVAssetReader decode with exact-frame API, hysteresis, reduced resolution | File-video provider implementing contract (preroll/seek/keyframe hints, ring, zero-copy leases); its codec tricks stay provider-internal |
| `backPlateSceneIndex.cpp` alpha/depth edits | Core hdsi changes build alpha material + 32x32 depth-displaced grid; depth reads scene globals directly | Backplate is a **consumer** of multi-plane leases: color=image, alpha=alpha:image, depth=depth:image; readiness/preroll shared across planes; depth grid samples a ready depth plane lease with its own completion; no hidden global current frame |
| `videoDepthDecodeSession` + `backPlateVideoDepthSamplerRegistry` | Separate depth decoder and hdsi sampler registry keyed by extension | Depth is a `PlaneRole::Depth` payload on a file-video/composite source (or separate provider composed); registry becomes source/provider registry, not backplate-specific hdsi extension |
| `BackPlateAPI` schema default/docs edits | Core schema default changed 1.0 -> 0.1 | Content + docs concern; plugin/contract should not require core schema default change; author explicit values |
| `UsdGeomBackPlate` material expansion (`UsdUVTexture` + UnlitSurface) | Backplate synthesizes material network then static Hio texture path | For plain RGB video, provider registry should claim image source before static Hio; longer-term backplate could consume dynamic source directly without exposing UsdUVTexture compatibility as the only path |

## 2. Depth and alpha as first-class planes

- **One frame identity, multiple planes.** A video/capture source should return color, alpha
  and depth planes with shared `frameTime`, `validRange`, `generation`, and optional per-plane
  readiness. A composite source can combine separate providers (e.g. color movie + alpha
  matte movie + Cinematic disparity movie) with synchronization policy.
- **Depth readiness is separate from color.** `BackPlate` depth-grid vertex evaluation
  needs to know whether the depth plane is ready, pending, stale, or fallback before
  sampling; if depth is pending, renderer can choose flat card (no displacement), last
  depth, or explicit fallback rather than silently sampling frame 0 or a stale global.
- **Preroll covers all planes.** Seek/scrub scheduler issues preroll for every required
  plane and reports aggregate readiness; latency hint uses max/aggregate of plane pipelines.
- **Zero-copy depth.** Cinematic disparity/depth surfaces should follow the same
  native-handle/lease/fence rules as color; CPU depth maps (e.g. 32x32 grid sampling) can be
  a valid lower-bandwidth consumer strategy.
- **Geometry/material consumption.** In the fork, hdsi modifies generated mesh and material
  network for alpha/depth. On the contract foundation, the backplate consumer layer can be a
  renderer-side adapter (or upstreamed core feature) that queries leases and builds/updates
  the displaced mesh/material only when plane generations change. No per-frame core hdsi
  rewrites or global singleton time.

## 3. Procedural and live-camera generalization

- Procedural generator: synchronous ready source or async GPU compute source; generation
  bumps on parameter changes; zero-copy output texture owned by provider or Storm target.
- Live camera: latest-frame-only source; staleness and capture latency hints; ring buffer
  leases; optional synchronized depth/alpha sensors.
- Image sequences: file-video provider variant with frame-index timebase and stateless seek
  semantics; useful as a deterministic test provider and fallback for offline render farms.

## 4. Migration path from fork to contract

1. Keep fork as behavioral reference/tests; do not carry hdsi backplate edits into baseline.
2. Define/prototype contract types + in-memory synthetic providers + scheduler in copied hdSt.
3. Add minimal stock-USD-compatible integration hooks (provider resolution in material
   network / dynamic texture object lifecycle) and upstream proposal.
4. Port `videoDecodeSession` behind a file-video provider; verify zero-copy Metal and
   readiness/preroll behavior against fork test scenes.
5. Re-express backplate alpha/depth as multi-plane consumer; decide core upstream feature vs
   project-owned optional plugin.
