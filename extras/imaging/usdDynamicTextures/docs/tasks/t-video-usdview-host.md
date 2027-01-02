# Add usdview/usdrecord host bridge for dynamic video textures

## Goal
Provide the host integration that stock `usdview`/`usdrecord` need to display
and play dynamic video textures through the contract: create a per-render-
session `HdDynamicTextureSession`, register `FileVideoProvider` (and synthetic/
FFmpeg providers as appropriate), install the resolver on the session's
`HdStResourceRegistry`, map stage time (`HdSceneGlobalsSchema` currentFrame /
timeCodesPerSecond or host runtime context) into `FrameContext`, and provide a
sample USD scene for visual playback.

## Scope
Exploration-tree host/plugin bridge and demo scene; no core schema changes and
no BackPlateAPI alpha/depth work. Must keep the integration opt-in/session-
scoped (no process-global last-stage-frame singleton).

## Exit
Stock `usdview` (or equivalent host launch) opened on the sample scene displays
the decoded video, advances/scrubs with stage time, holds last-ready while
pending, and releases leases cleanly; documented launch command and tests.

## Done
- Added `src/plugin/DynamicTextureHost.{h,cpp}` (`DynTexInstallHostResolver`
  creates per-registry HdDynamicTextureSession + registers FileVideoProvider +
  installs resolver; HdDynamicTextureHostUpdateStageTime maps stage frame/TCPS
  to FrameContext).
- Added `src/plugin/DynamicTextureHostSceneIndexPlugin.{h,cpp}` + plugInfo type
  `HdDynamicTextureHostSceneIndexPlugin`: observes HdSceneGlobalsSchema
  currentFrame/timeCodesPerSecond and forwards stage time updates.
- Added live hdSt opt-in hook `patches/hdst-host-resolver-autoinstall.patch` in
  `HdStRenderDelegate::SetDrivers` gated by `DYNTEX_HOST_BRIDGE_PLUGIN`; built
  and installed hdSt to ~/usd-261029.
- Added sample `testdata/video_storm_sample.usda` (existing-style relative
  video asset `@file_video_h264.mov@`, UsdUVTexture->UsdPreviewSurface) and
  `scripts/test_video_usdview_host.py`.
- Verified live `testusdview` with env
  `DYNTEX_HOST_BRIDGE_PLUGIN=hdStDynamicTextures`:
  `HOST_BRIDGE_USDVIEW_OK changed=22185 colored=1960`; screenshots
  `host_frame0.png`/`host_frame8.png` show video patches changing at stage
  frames 0 -> 8. Documented launch/test commands and limitations in
  `docs/usdview-host-bridge.md`.
