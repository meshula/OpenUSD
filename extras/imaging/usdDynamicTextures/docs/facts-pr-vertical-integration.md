# Facts

## f-dyntex-pr-vertical-integration
- category: architecture
- tags: dyntex,pr,vertical,hdst,usdview
- about: t-pr-vertical-integration

HdStRenderDelegate::SetDrivers now installs HdStCreateProcTextureResolver() into the session HdStResourceRegistry if none is already set, controlled by env setting HDST_ENABLE_PROC_TEXTURE_RESOLVER (default true); hosts can override via SetDynamicTextureResolver or disable via env. Direct HdStResourceRegistry still defaults to no resolver. Updated dynamicTextureResolver docs, CHANGELOG, and tests: testHdStProcTextureResolver verifies direct registry null + render delegate default resolver claims proc-smpte and declines stock; testHdStDynamicTextureHooks H1 updated for render delegate default plus setter/clear. Both CTests pass in ~/usd-video-pr.
