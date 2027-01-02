# PR to Pixar: upstream hdSt dynamic texture hook package

Group: `g-pr-pixar` under `p-dyntex`. This is the prerequisite gate for the
video codec (`ph-video`) and big-picture (`ph-big-picture`) subprojects.

## Scope of the upstream PR

Keep the upstream core patch minimal, generic, and free of project/video/backplate
policy, plus a small optional confirmation vertical built only on the hooks:

1. `HdStDynamicTextureResolver` interface (session-scoped hook on
   `HdStResourceRegistry`: `PrepareFrame` + `ResolveTextureIdentifier`).
2. `HdStMaterialNetwork` resolver dispatch for texture file asset/string paths
   before stock static UV/UDIM/Ptex dispatch (fall-through unchanged).
3. `HdStDynamicUvTextureImplementation::PollForUpdate` (default false) and
   `OnTextureObjectDestroyed` (default no-op); dynamic-only poll in
   `HdSt_TextureObjectRegistry::Commit` — no `IsAlwaysDirty`.
4. Public `HdStDynamicUvTextureObject::GetResourceRegistry()/GetHgi()` getters.
5. `HdStRenderDelegate::CommitResources` calls resolver `PrepareFrame()` before
   resource commit.
6. Built-in private procedural provider (`proc-smpte://`): 75% SMPTE color bars
   with running 8x8 bitmap `HH:MM:SS:FF` timecode overlay, deterministic fixed
   `time` option; installed by `HdStRenderDelegate` by default behind
   `HDST_ENABLE_PROC_TEXTURE_RESOLVER` (default true) and safely separable.
7. `usdview` sample/testenv scene `smpteBars.usda` + `testUsdviewDynamicTexture`
   CTest showing the texture in situ in usdview.

Out of scope: video codecs, Apple AVFoundation/VideoToolbox, backplate hdsi
changes, schema changes, contract scheduler/session/providers (stay in project
plugin).

## Branch/build evidence

- PR repo: `/Users/domenico/lab/crucible/OpenUSD-video-PR/OpenUSD`
- Branch: `dynamic-texture-hook` at commit `1009307cf` (5 commits ahead of
  upstream base `c90657089`; 18 files, +2176/−19)
- Commit series (cherry-pickable):
  1. `dd1e94b91` — hooks + API docs
  2. `745659f99` — generic `testHdStDynamicTextureHooks`
  3. `7892a64fe` — procedural SMPTE bars/timecode provider +
     `testHdStProcTextureResolver`
  4. `e57fc2be2` — default resolver install in `HdStRenderDelegate`
  5. `1009307cf` — usdview sample + `testUsdviewDynamicTexture`
- Patch copy: `patches/hdst-dynamic-texture-hooks.patch` (regenerated from
  `git diff c90657089` in the PR repo, covering all 5 commits; note cloned dev
  CMakeLists had `PRIVATE_HEADERS` context, header line added manually)
- PR description: `docs/pr-to-pixar-pr-description.md` (title, motivation,
  API lifecycle/threading, defaults/backwards compatibility, test plan)
- Build: `/Users/domenico/usd-video-pr` via `build_usd.py` in `llm-work`
  Python 3.11.15 (OpenUSD 0.27.2), tests enabled (1,726 CTests), usdview
  enabled after installing PySide6/PyOpenGL; build log in
  `build/usd-video-pr-build.log`.
- Upstream tests in `~/usd-video-pr/build/OpenUSD`:
  - `testHdStDynamicTextureHooks` — H1–H5 + stock UV/UDIM dispatch.
  - `testHdStProcTextureResolver` — SMPTE/timecode rendering, resolver
    lifecycle, default install.
  - `testUsdviewDynamicTexture` — usdview loads `smpteBars.usda`, sees
    distinct color bars, and observes running timecode change.
  All three pass via
  `ctest -R '^(testHdStDynamicTextureHooks|testHdStProcTextureResolver|testUsdviewDynamicTexture)$'`.
- Manual usdview confirmation:
  `usdview pxr/usdImaging/bin/testusdview/testenv/testUsdviewDynamicTexture/smpteBars.usda`
  (in the `~/usd-video-pr` build path or after installing the PR build).

## Remaining PR tasks

- `t-pr-submit`: open PR against the upstream OpenUSD project, drive review,
  record link/feedback/disposition.

## Gating

`r-pr-pixar` (review gate for `g-pr-pixar`) blocks `t-video-provider`,
`t-video-storm`, `t-video-legacy-compat`, and all `ph-big-picture` tasks
(`t-big-picture-multplane`, `t-big-picture-backplate`,
`t-big-picture-procedural-live`, `t-big-picture-upstream`). Video codecs and
downstream feature work proceed only after the PR package is accepted/merged
(or the group gate is explicitly waived).
