# Native streaming video playback in Storm

Task: `t-video-storm`.

## Implemented integration

### H6 prototype: HgiMetal IOSurface import

- Patch: `patches/hgimetal-iosurface-import.patch`
- Applied to live source `/Users/domenico/lab/USD`:
  - `pxr/imaging/hgiMetal/hgi.{h,mm}`: added
    `HgiMetal::CreateTextureFromIOSurface(HgiTextureDesc const&, IOSurfaceRef, size_t plane)`
    wrapping an existing IOSurface plane with
    `newTextureWithDescriptor:iosurface:plane:` (no allocation/copy).
  - `pxr/imaging/hgiMetal/texture.{h,mm}`: added the matching
    `HgiMetalTexture` wrapper constructor (single-mip, shared storage).
- Rebuilt `hgiMetal` in `/Users/domenico/usd-261029/build/USD` and installed
  `libusd_hgiMetal.dylib` + headers into `/Users/domenico/usd-261029`.

### Plugin adapter GPU path

- `src/plugin/HdStVideoTextureBridge.{h,mm}` (ObjC++, Apple) recognizes a
  `FileVideoProvider` zero-copy Color plane (`GpuTexturePayload`, backend
  Metal, handleType `CVPixelBuffer`, biplanar Y/CbCr descriptor).
- Wraps plane 0 (Y, `HgiFormatUNorm8`) and plane 1 (interleaved CbCr,
  `HgiFormatUNorm8Vec2`) as HgiMetal textures via
  `CreateTextureFromIOSurface`; no CPU readback of the decoded frame.
- Creates a `HgiFormatFloat16Vec4` output texture on the
  `HdStDynamicUvTextureObject`, runs a GLSLFX compute shader
  (`plugin/resources/videoTexture.glslfx`) converting limited-range BT.709
  YCbCr (4:2:0 or 4:2:2) to RGBA and flipping to HdSt's bottom-up texture
  orientation.
- Submits the compute with `SubmitComputeWork(WaitUntilCompleted)`, destroys
  temporary plane textures, and then notifies the scheduler lease completion.
  This is the prototype GPU completion path; it is intentionally synchronous
  per new generation.
- `HdStDynamicTextureAdapter.cpp` now routes GPU Color planes to the bridge;
  CPU fallback payloads continue through the stock `HdStTextureCpuData` upload
  path and are row-flipped when marked `TextureOrigin::TopLeft`.
- Plugin resources include `videoTexture.glslfx` (configured into the staged
  plugin resource directory and installed/deployed with the plugin).

### Provider readiness/flush fix

While integrating the real Storm render loop, found and fixed a provider
coalescing bug: `FileVideoSource::Prefetch` could coalesce a new-epoch request
for the same target with an in-flight stale-epoch decode after `Flush`, causing
the target to be dropped. The source now tracks `_decodingEpoch` and only
coalesces with an in-flight decode from the current epoch.

## Verification

Test: `dyntex_video_storm_smoke`
(`src/contract/VideoStormSmokeTests.cpp`, **49 checks**, Apple/Storm).

Coverage:

1. **Adapter GPU commit** (Hgi + `HdSt_ResourceRegistry` +
   `HdSt_TextureHandleRegistry`):
   - resolver claims `file-video://` path; GPU zero-copy conversion produces
     a 64x48 `HgiFormatFloat16Vec4` texture with non-black pixels;
   - same-target commit does not rebind;
   - advancing target binds a new generation and changes converted pixels;
   - destroying the texture handle releases all leases (`leasesOutstanding` 0).
2. **Full Storm USD render** via `UsdImagingGLEngine` with a programmatic
   usda scene (`UsdUVTexture` -> `UsdPreviewSurface` on a mesh, resolver
   installed on the shared HdSt resource registry), run for **both** GPU
   zero-copy (`file-video://...`) and CPU fallback
   (`file-video://...?backend=cpu`) asset paths:
   - first render shows fallback while the initial decode is pending, then
     binds the decoded video and renders visible colored pixels;
   - artificial `decodeDelayMs=100` keeps the next target pending and verifies
     hold-last-ready (AOV stays on the previous frame, no new lease bound);
   - pending target eventually binds a new generation; frame 4 and frame 8
     AOV pixels change on advance;
   - camera-only tumble at unchanged target leaves bind count and prefetch
     count unchanged (no decode/recommit churn);
   - rapid scrub (12 -> 4 -> 16) coalesces/flushes to final frame 16, keeps
     outstanding leases bounded, and final AOV differs from frame 8;
   - engine/render-index teardown unregisters the texture and drops all leases
     to zero.

Latest local run report:

```text
video storm adapter: firstCommit=0.073s nextFrame=0.008s prepared=64 prefetches=2
video storm USD [gpu]: firstFrame=0.170s binds=4 fallbacks=1 prefetches=6 dropped=2 outstanding=1 prepared=179 prerollMiss=0 late=0
video storm USD [cpu]: firstFrame=0.151s binds=4 fallbacks=1 prefetches=6 dropped=2 outstanding=1 prepared=226 prerollMiss=0 late=0
video storm smoke: OK (49 checks)
```

`./scripts/build.sh` passes **9/9 CTests** (including `dyntex_video_storm_smoke`
and `dyntex_file_video_provider_smoke`). Plugin + `videoTexture.glslfx`
resource deployed to `/Users/domenico/usd-261029` via `scripts/deploy.sh --check`.

## Notes and limits

- The H6 `CreateTextureFromIOSurface` API is a live-prefix/exploration patch
  (`patches/hgimetal-iosurface-import.patch`), not part of the upstream PR.
- GPU conversion currently blocks the render thread on
  `SubmitComputeWork(WaitUntilCompleted)` per new generation (prototype
  completion fence stand-in; measured first frame includes Hgi/shader/startup
  costs). Steady-state async fence/lease retirement is future work.
- File-video provider is RGB color-only here; alpha/depth multi-plane,
  auto-resolution/proxy selection, and BackPlateAPI compatibility remain
  separate tasks (`t-big-picture-*`); stock `UsdUVTexture` and RGB
  `BackPlateAPI.image` legacy-path compatibility is covered in
  `docs/legacy-video-compat.md`.
