# Facts

## f-dyntex-pr-upstream-tests
- category: workflow
- tags: dyntex,pr,tests,hdst
- about: g-pr-pixar

Completed t-pr-upstream-tests. Added pxr/imaging/hdSt/testenv/testHdStDynamicTextureHooks.cpp and CMake build/CTest registration in pxr/imaging/hdSt/CMakeLists.txt on dynamic-texture-hook. Test covers H1 resolver registry set/null, H2 material-network claim/decline/stock UV+UDIM, H3 PollForUpdate false/true/false no-always-dirty plus OnTextureObjectDestroyed once, H4 GetResourceRegistry/GetHgi in Load/Commit/destroy, H5 CommitResources calls PrepareFrame before polling each commit. Built/installed ~/usd-video-pr; ctest -R '^testHdStDynamicTextureHooks$' passed and direct --offscreen printed OK. Changes staged (2 files, +557); workspace full patch regenerated from git diff --cached c90657089: 12 files, +811/-19. Frontier now t-pr-submit.
