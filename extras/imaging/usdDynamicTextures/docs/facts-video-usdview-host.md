# Facts

## f-dyntex-video-usdview-host-done
- category: architecture
- tags: dyntex,video,usdview,host,storm
- about: t-video-usdview-host

Completed t-video-usdview-host. Added live hdSt opt-in hook patches/hdst-host-resolver-autoinstall.patch in HdStRenderDelegate::SetDrivers gated by DYNTEX_HOST_BRIDGE_PLUGIN (PlugRegistry load + dlopen + DynTexInstallHostResolver) and installed hdSt live. Added plugin DynamicTextureHost.{h,cpp} (per-HdStResourceRegistry host HdDynamicTextureSession + RegisterFileVideoProvider + resolver + FrameContext) and DynamicTextureHostSceneIndexPlugin observing HdSceneGlobalsSchema currentFrame/timeCodesPerSecond -> FrameContext.defaultTargetTime=frame/tcps/tolerance=.5/tcps. Added testdata/video_storm_sample.usda stock UsdUVTexture relative @file_video_h264.mov@ scene and scripts/test_video_usdview_host.py. Verified live /Users/domenico/usd-261029/bin/testusdview with PXR_PLUGINPATH_NAME live + DYNTEX_HOST_BRIDGE_PLUGIN=hdStDynamicTextures: HOST_BRIDGE_USDVIEW_OK changed=22185 colored=1960; screenshots show video patches changing frame0->frame8. Docs docs/usdview-host-bridge.md. Plugin + shader deployed live. Next t-video-legacy-compat now unblocked; also t-video-ffmpeg pending; r-video review remains.
