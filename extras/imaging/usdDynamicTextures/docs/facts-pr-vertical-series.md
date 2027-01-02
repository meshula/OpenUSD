# Facts

## f-dyntex-pr-vertical-series
- category: workflow
- tags: dyntex,pr,vertical,commits,usdview,smpte
- about: g-pr-pixar

Completed t-pr-vertical-provider, t-pr-vertical-integration, t-pr-vertical-demo, t-pr-commits. PR branch dynamic-texture-hook is clean at 1009307cf (5 commits over c90657089): dd1e94b91 hooks/docs, 745659f99 hook tests, 7892a64fe SMPTE bars/timecode provider + test, e57fc2be2 default resolver install in HdStRenderDelegate (HDST_ENABLE_PROC_TEXTURE_RESOLVER opt-out), 1009307cf usdview smpteBars.usda sample + testUsdviewDynamicTexture. Full patch 18 files +2176/-19; ~/usd-video-pr all 3 CTests pass; usdview screenshot confirmed 7 SMPTE bars + running bitmap timecode. Frontier t-pr-submit.
