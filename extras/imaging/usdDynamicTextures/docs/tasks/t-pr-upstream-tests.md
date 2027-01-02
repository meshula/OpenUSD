# Add upstream hdSt hook tests to PR branch

## Goal
Put durable upstream tests in the OpenUSD PR branch (not only the project plugin harness) for H1-H5: resolver registry/material-network dispatch, PollForUpdate/no-always-dirty dynamic commit, OnTextureObjectDestroyed cleanup, CommitResources PrepareFrame, stock static UV/UDIM/dynamic-UV regression.

## Scope
OpenUSD testenv/CTest source changes suitable for upstream contribution; generic API coverage, no project contract dependency.

## Exit
Targeted hdSt CTests pass in `~/usd-video-pr` build and changes are staged on `dynamic-texture-hook`.

## Done
- Added `pxr/imaging/hdSt/testenv/testHdStDynamicTextureHooks.cpp` and
  registered `testHdStDynamicTextureHooks` build/CTest entries in
  `pxr/imaging/hdSt/CMakeLists.txt`.
- Coverage:
  - H1: resolver null default, setter/getter, clearing.
  - H2: no-resolver stock UV dispatch, resolver-claimed dynamic identifier,
    resolver-declined fall-through to stock UV and stock UDIM dispatch.
  - H3: default `PollForUpdate` false, dynamic commit polling with false
    (no reload/recommit), true (Load/Commit), then false again (no
    always-dirty), and `OnTextureObjectDestroyed` exactly once during
    garbage collection.
  - H4: `GetResourceRegistry()`/`GetHgi()` verified in Load, Commit, and
    OnTextureObjectDestroyed.
  - H5: `HdStRenderDelegate::CommitResources` calls `PrepareFrame` once per
    commit, before dynamic texture polling, using a dedicated Hgi/render
    index.
- Built in `~/usd-video-pr/build/OpenUSD` (after cmake reconfigure), installed
  to `~/usd-video-pr`, and ran:
  - `ctest -R '^testHdStDynamicTextureHooks$' --output-on-failure` -> passed.
  - Direct test binary `testHdStDynamicTextureHooks --offscreen` -> OK.
- Staged test file and CMakeLists change on branch `dynamic-texture-hook`;
  regenerated workspace patch from `git diff --cached c90657089` (12 files,
  +811/-19).

Note: running the pre-existing image-diff hdSt tests via CTest in this shell
fails only in the external `idiff` tool (`/Users/domenico/usd-video` OpenColorIO
missing `libexpat.1.dylib`); the test binaries themselves print OK.
