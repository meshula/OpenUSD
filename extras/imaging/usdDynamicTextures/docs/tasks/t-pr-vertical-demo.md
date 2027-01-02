# Add usdview-loadable sample scene and usdview/hdSt confirmation tests

## Goal
Add a sample USD scene under testenv that shows the procedural SMPTE bars and
running timecode in stock usdview after pulling/building the PR. Add a
usdview/CTest confirmation that loads the sample, verifies the texture is
visible, and verifies timecode update behavior.

## Exit
Sample scene loads in built usdview and clearly displays SMPTE bars + running
bitmap timecode; targeted tests pass in ~/usd-video-pr; clear manual command
documented in PR description.

## Done
Added `pxr/usdImaging/bin/testusdview/testenv/testUsdviewDynamicTexture/smpteBars.usda`
and `testUsdviewDynamicTexture.py`, registered `testUsdviewDynamicTexture` in
`testusdview/CMakeLists.txt`; commit `1009307cf`. Verified in
`~/usd-video-pr` with testusdview screenshot showing all 7 SMPTE bars and
readable running timecode (sample changed 00:00:00:16 then advanced next
frame); CTest passes.
