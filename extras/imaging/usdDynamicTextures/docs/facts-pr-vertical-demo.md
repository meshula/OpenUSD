# Facts

## f-dyntex-pr-vertical-demo
- category: workflow
- tags: dyntex,pr,vertical,usdview,smpte,sample
- about: t-pr-vertical-demo

Added usdview testenv sample pxr/usdImaging/bin/testusdview/testenv/testUsdviewDynamicTexture/smpteBars.usda (UsdUVTexture file=proc-smpte://bars?fps=24&width=640&height=360&scale=4&padding=12 on a card with UsdPreviewSurface+UsdPrimvarReader+DomeLight+Camera) and test script checking visible distinct color bars and wall-clock timecode change across frames; registered CTest testUsdviewDynamicTexture in testusdview/CMakeLists.txt. Also fixed Hgi vertical row flip in procTextureResolver so Storm renders bars top-down. Verified manually with testusdview screenshot showing SMPTE bars + readable running timecode; ctest -R '^testUsdviewDynamicTexture$' passed in ~/usd-video-pr. Manual: usdview pxr/usdImaging/bin/testusdview/testenv/testUsdviewDynamicTexture/smpteBars.usda.
