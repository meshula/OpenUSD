# Review: native streaming video in Storm

Reviewer: colleague review performed in session, 2027-01-01
Verdict: **LGTM / approved for the exploration phase** (ph-video complete, with
recorded follow-ups below)

## Scope reviewed

- `docs/tasks/t-video-{provider,storm,usdview-host,legacy-compat,ffmpeg}.md`
- `docs/file-video-provider.md`, `docs/video-storm-integration.md`,
  `docs/usdview-host-bridge.md`, `docs/legacy-video-compat.md`,
  `docs/ffmpeg-video-provider.md`
- `include/usdDynamicTextures/{FileVideoProvider,FFmpegVideoProvider,HdStSession}.h`
- `src/video/FileVideoProvider.mm`, `src/video/FFmpegVideoProvider.cpp`
- `src/plugin/{HdStDynamicTextureAdapter.cpp,HdStVideoTextureBridge.mm,
  DynamicTextureHost.cpp,DynamicTextureHostSceneIndexPlugin.cpp}`
- `src/contract/{FileVideoProviderSmokeTests.cpp,VideoStormSmokeTests.cpp,
  FFmpegVideoProviderSmokeTests.cpp}`
- `testdata/{file_video_h264.mov,file_video_prores.mov,video_storm_sample.usda,
  backplate_video_sample.usda}`
- `scripts/test_video_usdview_host.py`, `scripts/test_video_backplate.py`
- `patches/{hgimetal-iosurface-import.patch,hdst-host-resolver-autoinstall.patch,
  hdst-backplate-displacement-swizzle.patch}`

## Requirement coverage verified

- **Source identity/provider resolution (DYN-REQ-001/002):** session-scoped
  registry resolves explicit `file-video`/`ffmpeg-video`, URI schemes, and
  legacy `.mov/.mp4/.m4v/.qt` paths; non-video and unknown sources fall through;
  provider-claimed open failures emit explicit diagnostics (`SourceOpenFailed`,
  `UnsupportedBackend`) instead of silently loading static images.
- **Explicit target time/readiness/generation (DYN-REQ-004/006-011):**
  render path methods are non-blocking; `PrepareFrame` drives prefetch/preroll;
  readiness states, hold-last-ready, generation-based `PollForUpdate` commit,
  no-change on same target, and scrub/Flush epoch coalescing are exercised for
  the AVFoundation, FFmpeg, and hdSt adapter paths.
- **Zero-copy and CPU payloads (DYN-REQ-012-015):**
  - AVFoundation emits CVPixelBuffer/IOSurface biplanar YCbCr leases; Storm
    imports via `CreateTextureFromIOSurface` + `videoTexture.glslfx` and commits
    Float16Vec4 output for GPU playback.
  - CPU RGBA fallback (AVFoundation `backend=cpu` and FFmpeg default) flows
    through `HdStTextureCpuData`; lease lifetime/eviction/release accounting is
    checked under concurrent leases and teardown.
  - FFmpeg negotiates GPU requests to CPU when `cpuFallback=true` and returns
    explicit `UnsupportedBackend` when fallback is disabled.
- **Session isolation/no global playback state (DYN-REQ-019/020):**
  provider sessions and decoders are per-source; two same-file sources at
  different target times do not bleed. Host bridge sessions are per
  `HdStResourceRegistry*` (see follow-up 1 for the stock multi-window host
  caveat).
- **Compatibility (DYN-REQ-022):** stock `UsdUVTexture` and plain RGB
  `UsdGeomBackPlateAPI.image` scenes render through the generic resolver path;
  static asset paths and upstream PR hook boundaries remain untouched by
  provider-specific logic.

## Verification evidence

- `./scripts/build.sh`: **10/10 CTests pass** (includes AVFoundation provider
  smoke, Storm video smoke **85 checks** including RGB BackPlate render,
  FFmpeg provider smoke **99 checks**, hdSt wiring, stress tests).
- Live `testusdview` with `DYNTEX_HOST_BRIDGE_PLUGIN=hdStDynamicTextures`:
  - `testdata/video_storm_sample.usda`:
    `HOST_BRIDGE_USDVIEW_OK changed=22185 colored=1960`
  - `testdata/backplate_video_sample.usda`:
    `HOST_BRIDGE_BACKPLATE_OK colored=1547 changed=4833`
- `scripts/deploy.sh --check`: plugin, shader resource, headers deployed to
  `/Users/domenico/usd-261029`; plugin probe loads `hdStDynamicTextures` and
  `HdDynamicTextureProbeSceneIndexPlugin`.
- Storm perf evidence recorded in `docs/video-storm-integration.md`:
  adapter first commit ~0.07s / next frame ~0.008s; USD GPU/CPU first frame
  ~0.12-0.17s with binds/fallback/lease counts stable.

## Findings / follow-ups (not blocking ph-video)

1. **Stock host multi-stage/multi-window isolation:** the exploration host
   bridge updates all host sessions from one scene-index stage-time observer.
   Per-window/per-stage targeting should be threaded through the host runtime
   before production use; documented in `docs/usdview-host-bridge.md`.
2. **GPU async completion:** Storm video conversion currently uses synchronous
   `SubmitComputeWork(WaitUntilCompleted)` per new generation (prototype fence
   stand-in). Steady-state async fence/lease retirement remains future work.
3. **FFmpeg payload backend:** FFmpeg provider is CPU RGBA only; zero-copy
   VideoToolbox surfaces through FFmpeg are not implemented and are rejected
   explicitly when fallback is disabled.
4. **Live-prefix exploration patches:** H6 HgiMetal IOSurface import, opt-in
   hdSt host resolver auto-install, and the BackPlate displacement shader
   scalar fix are live-prefix patches, not part of the upstream PR package.
   (The BackPlate shader fix addresses a stock scalar accessor compile error
   for RGB backplates.)
5. **Benign note:** a plain RGB backplate without a depth image still logs the
   stock hdSt fallback warning for the empty depth texture path; rendering and
   frame updates are unaffected.

## Disposition

Approve `ph-video` for the exploration contract and prototype. The remaining
items are explicitly deferred to big-picture/upstream/host-runtime work and do
not invalidate the contract or demo evidence.
