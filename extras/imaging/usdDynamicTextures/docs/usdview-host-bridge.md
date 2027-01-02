# usdview / usdrecord host bridge

Task: `t-video-usdview-host`.

## What it does

Stock `usdview`/`usdrecord` normally never create a dynamic texture session or
install a resolver on Storm's `HdStResourceRegistry`. This bridge makes that
opt-in through an environment variable without changing stock behavior when
unset.

### Live hdSt opt-in hook

- Patch: `patches/hdst-host-resolver-autoinstall.patch`
- Applied to live `/Users/domenico/lab/USD/pxr/imaging/hdSt/renderDelegate.cpp`
  and installed to `/Users/domenico/usd-261029`.
- In `HdStRenderDelegate::SetDrivers`, if `DYNTEX_HOST_BRIDGE_PLUGIN` is set:
  - looks up that Hydra plugin by name via `PlugRegistry`,
  - loads it,
  - `dlopen`s the plugin library and calls exported C symbol
    `DynTexInstallHostResolver(HdStResourceRegistry*)`.

Unset: stock render delegate behavior is unchanged.

### Plugin host bridge

- `src/plugin/DynamicTextureHost.{h,cpp}`:
  - `DynTexInstallHostResolver(HdStResourceRegistry*)` creates one
    `HdDynamicTextureSession` per resource registry, registers
    `FileVideoProvider`, sets an initial `FrameContext`, installs
    `session->GetResolver()` via `registry->SetDynamicTextureResolver(...)`,
    and keeps the session alive for the registry lifetime.
  - `HdDynamicTextureHostUpdateStageTime(currentFrame, tcps)` maps stage time
    to `FrameContext.defaultTargetTime = currentFrame / tcps`,
    `defaultTolerance = 0.5 / tcps`, `playing=true`, `playbackRate=1`, and
    updates the session(s). No process-global last-stage-frame is used; stage
    time comes only from the scene index observer below.
- `src/plugin/DynamicTextureHostSceneIndexPlugin.{h,cpp}`:
  - registered as `HdDynamicTextureHostSceneIndexPlugin` in
    `plugin/plugInfo.json.in` for renderer `"GL"`.
  - pure-passthrough scene index that observes
    `HdSceneGlobalsSchema` `currentFrame` + `timeCodesPerSecond` locators and
    calls `HdDynamicTextureHostUpdateStageTime` on changes/initial state.

### Sample scene and test script

- Sample scene: `testdata/video_storm_sample.usda`
  - stock `UsdUVTexture` + `UsdPreviewSurface` + `UsdPrimvarReader_float2` on a
    card, with `asset inputs:file = @file_video_h264.mov@` (existing-style
    relative video asset path in the same directory).
  - stage `timeCodesPerSecond = 24`, `startTimeCode = 0`, `endTimeCode = 24`.
- Automated usdview check: `scripts/test_video_usdview_host.py`
  - samples frame 0 and frame 8 through the real `testusdview` launcher,
    saves screenshots, asserts colored video pixels are present and the
    rendered viewport changes when stage time advances.

## Launch command

From `/Users/domenico/lab/crucible/usd-dynamic-textures`:

```sh
PYTHONPATH=/Users/domenico/usd-261029/lib/python3.13/site-packages \
DYLD_LIBRARY_PATH=/Users/domenico/usd-261029/lib \
PXR_PLUGINPATH_NAME=/Users/domenico/usd-261029/plugin/usd \
DYNTEX_HOST_BRIDGE_PLUGIN=hdStDynamicTextures \
/Users/domenico/usd-261029/bin/usdview \
    testdata/video_storm_sample.usda
```

Scrub/play the usdview timeline: `HdSceneGlobalsSchema.currentFrame` dirty
notifications update the session target time; the provider decodes on its
worker, and Storm binds new video generations only when ready. Camera-only
tumbles/redraws with unchanged stage time do not change target/committed
generation.

Automated `testusdview` check:

```sh
PYTHONPATH=/Users/domenico/usd-261029/lib/python3.13/site-packages \
DYLD_LIBRARY_PATH=/Users/domenico/usd-261029/lib \
PXR_PLUGINPATH_NAME=/Users/domenico/usd-261029/plugin/usd \
DYNTEX_HOST_BRIDGE_PLUGIN=hdStDynamicTextures \
/Users/domenico/usd-261029/bin/testusdview \
    --testScript scripts/test_video_usdview_host.py \
    testdata/video_storm_sample.usda
```

Latest verification:

```text
HOST_BRIDGE_USDVIEW_OK changed=22185 colored=1960
```

Screenshots from the test (`host_frame0.png`, `host_frame8.png`) show the card
with gray/green video patches changing between stage frames 0 and 8.

## Notes / limitations

- Opt-in via `DYNTEX_HOST_BRIDGE_PLUGIN=hdStDynamicTextures`; requires the
  deployed plugin + resource shader and `PXR_PLUGINPATH_NAME` pointing at the
  live plugin directory.
- Host sessions are tracked per `HdStResourceRegistry*` in this exploration
  bridge (not a contract API). The scene index observer updates active host
  sessions; multi-stage/multi-window isolation for the stock app host remains
  a host-runtime follow-up.
- `usdrecord` uses the same HdSt hook and receives the resolver, but its
  typical single-render-per-frame offline mode may render before the async
  decode worker completes (initial fallback); a blocking/offline-ready render
  mode is not part of this task.
- The live hdSt hook and H6 HgiMetal extension are exploration patches on the
  live prefix, not upstream PR changes.
