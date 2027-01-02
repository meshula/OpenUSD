# Upstream PR description: hdSt dynamic texture resolver hooks + procedural SMPTE bars/timecode example

Target: PixarAnimationStudios/OpenUSD (dev branch, 27.02.0)
Branch: `dynamic-texture-hook` in
`/Users/domenico/lab/crucible/OpenUSD-video-PR/OpenUSD` (commit series below)

## Title

Add optional hdSt dynamic texture resolver hooks with a procedural SMPTE
bars/timecode example

## Summary

This change adds a small, opt-in extension point to Storm/hdSt for resolving
material texture paths to dynamically supplied UV textures, without changing
stock static texture handling or introducing new USD schemas.

1. New `HdStDynamicTextureResolver` interface, installed per
   `HdStResourceRegistry` via `SetDynamicTextureResolver`/`GetDynamicTextureResolver`.
   It has two methods: `PrepareFrame()` (called once per
   `HdStRenderDelegate::CommitResources` before resource commit) and
   `ResolveTextureIdentifier(filePath, fallback, outIdentifier)` (called from
   `HdStMaterialNetwork` when a texture node has a string/`SdfAssetPath` file
   value).
2. `HdStMaterialNetwork` asks an installed resolver to claim a texture path
   before its existing static UV/UDIM/Ptex/fallback dispatch. If no resolver is
   installed, or it returns `false` for a path, existing dispatch runs
   unchanged.
3. `HdStDynamicUvTextureImplementation` gains two defaulted lifecycle hooks:
   `PollForUpdate` (default `false`) and `OnTextureObjectDestroyed` (default
   no-op). `HdSt_TextureObjectRegistry::Commit` polls dynamic UV texture
   objects via `PollForUpdate` before load/commit processing; this is
   content/readiness-driven, not an always-dirty flag.
4. `HdStDynamicUvTextureObject` exposes public `GetResourceRegistry()` and
   `GetHgi()` accessors for implementations that need backend/GPU handles.
5. `HdStRenderDelegate::CommitResources` calls `resolver->PrepareFrame()`
   before resource commit when a resolver is installed.
6. Built-in procedural texture resolver for `proc-smpte://` material paths:
   renders 75% SMPTE color bars with a running 8x8 bitmap `HH:MM:SS:FF`
   timecode overlay through `HdStDynamicUvTextureImplementation`. It is a
   self-contained upstream confirmation vertical with no external assets,
   codecs, or schemas.
7. `HdStRenderDelegate` installs that procedural resolver on its session
   registry by default (opt out with `HDST_ENABLE_PROC_TEXTURE_RESOLVER=0`;
   hosts can replace it with `SetDynamicTextureResolver`).
8. A usdview-loadable sample scene and CTest confirmation in
   `pxr/usdImaging/bin/testusdview/testenv/testUsdviewDynamicTexture/`.

Adds `CHANGELOG.md` Hydra entries and Doxygen-style comments on the new API
surface, dispatch sites, and procedural provider.

## Motivation

`HdStDynamicUvTextureImplementation` already lets a client own how a UB texture
loads and commits, but there is no supported way for a session/plugin to claim
a material texture file path during material network processing, or to ask hdSt
to poll a dynamic texture for content/readiness changes without marking it
unconditionally dirty. The new hooks fill those gaps while remaining generic:
they are not tied to any media type, codec, schema, or application policy.

To make the API concrete, the PR also includes a small vertical built only on
those hooks: a deterministic SMPTE bars + running timecode procedural texture.
It is useful on its own (a dependency-free test pattern for Storm materials),
and it demonstrates how the same extension point generalizes to streaming
sources without pulling that infrastructure into core OpenUSD.

## API, lifecycle, and threading

### `HdStDynamicTextureResolver`

- **Ownership**: held by `HdStResourceRegistry` via `std::shared_ptr`; scoped to
  that session, not process-global. Set before rendering/commits begin; pass
  null/empty to remove. `GetDynamicTextureResolver()` returns a borrowed
  pointer valid until the next setter call/registry destruction.
- **`PrepareFrame()`**: render thread, once per `CommitResources`, before
  `HdStResourceRegistry::Commit`. Intended for non-blocking scheduler/prefetch
  or per-frame timing state; must not block on I/O, decode, or GPU waits.
  Default no-op.
- **`ResolveTextureIdentifier(filePath, fallback, outIdentifier)`**: render
  thread during material synchronization (`HdStMaterialSync`) for a texture
  node's resolved string/`SdfAssetPath` value. Should be cheap and
  non-blocking: claim/construct an `HdStTextureIdentifier` carrying an
  `HdStDynamicUvSubtextureIdentifier` with a
  `HdStDynamicUvTextureImplementation`; do not decode, wait on I/O, or do GPU
  work. Return `false` to decline a path and let stock dispatch proceed.
  Identifiers should stay stable per source use so texture caching/material
  batching remains stable; content updates are signaled via `PollForUpdate`.

### `HdStDynamicUvTextureImplementation` additions

- **`PollForUpdate(textureObject)`**: non-blocking, render-thread poll called
  before the commit pass for dynamic UV texture objects. Return `true` only
  when this cycle needs `Load()`/`Commit()` (new ready content generation or a
  visible fallback/readiness transition). Returning `false` leaves the
  currently committed texture in place, avoiding per-frame upload churn.
  Default `false` preserves stock behavior for existing implementations.
- **`OnTextureObjectDestroyed(textureObject)`**: called from the dynamic UV
  texture object destructor to release staged/held leases, backend references,
  or other resources. Must be safe during registry cleanup and must not assume
  `Load()`/`Commit()` will follow. Default no-op.

### `HdStDynamicUvTextureObject` accessors

- `GetResourceRegistry()` / `GetHgi()` return borrowed, non-owning pointers
  valid while the texture object is alive and attached to its registry.
  Intended for use within `Load`/`Commit`/`OnTextureObjectDestroyed` under the
  same threading rules as those callbacks; do not retain beyond object
  lifetime.

### Built-in procedural confirmation vertical

- Private hdSt files: `procTextureResolver.h` / `procTextureResolver.cpp`.
- Claims `proc-smpte://` paths, e.g.
  `proc-smpte://bars?fps=24&width=640&height=360&scale=4&padding=12`.
- Query parameters: `fps`/`frameRate`, `width`, `height`, `scale`,
  `padding`, optional fixed `time` (seconds, deterministic/static), and
  `timecode`/`showTimecode` (`0`/`1`).
- Without fixed `time`, elapsed wall-clock time drives `PrepareFrame`/
  `PollForUpdate`; the timecode advances only when the frame changes, not
  every commit.
- `HdStRenderDelegate::SetDrivers` installs the resolver if the session
  registry has none and `HDST_ENABLE_PROC_TEXTURE_RESOLVER` is true (default).
  Direct `HdStResourceRegistry` construction still defaults to no resolver.
- `proc-smpte://` is the only path claimed; all stock static paths are
  untouched. The provider is a separate commit from the hooks and can be
  cherry-picked or omitted independently.

## Commit series (for cherry-picking)

1. `dd1e94b91` — generic hdSt dynamic texture resolver/lifecycle hooks and
   API docs/CHANGELOG entry.
2. `745659f99` — generic upstream `testHdStDynamicTextureHooks` coverage.
3. `7892a64fe` — procedural SMPTE bars/timecode provider and
   `testHdStProcTextureResolver`.
4. `e57fc2be2` — default installation in `HdStRenderDelegate` (with
   `HDST_ENABLE_PROC_TEXTURE_RESOLVER` opt-out) and test/doc updates.
5. `1009307cf` — usdview sample scene (`smpteBars.usda`) and
   `testUsdviewDynamicTexture` CTest.

Commits 1–2 are the generic hook API and can be taken alone. Commits 3–5 are
the self-contained confirmation vertical; omit commit 4 if the built-in
provider should not be installed by default, or omit 3–5 entirely.

## Default behavior and backwards compatibility

- Direct `HdStResourceRegistry` defaults to no resolver; stock
  material-network dispatch, resource commit, and all static
  UV/UDIM/Ptex/fallback behavior are unchanged when no resolver is installed
  or the resolver declines a path.
- `HdStRenderDelegate` installs the built-in `proc-smpte://` provider by
  default; it only claims that scheme, can be replaced via
  `SetDynamicTextureResolver`, and can be disabled with
  `HDST_ENABLE_PROC_TEXTURE_RESOLVER=0`.
- Resolver declines a path by returning `false`: stock dispatch runs
  unchanged.
- Existing `HdStDynamicUvTextureImplementation` subclasses: source-compatible
  because both new methods have defaults; `PollForUpdate` defaults to `false`
  (no per-frame polling), `OnTextureObjectDestroyed` defaults to no-op.
- No new USD schemas, value-resolution changes, or always-dirty texture flags.

## Test plan

- `testHdStDynamicTextureHooks` (`pxr/imaging/hdSt/testenv/`): generic hook
  coverage:
  - Material network dispatch: resolver claims a texture path and produces an
    `HdStTextureIdentifier` carrying a dynamic implementation; declining or
    absent resolver falls through to stock static dispatch.
  - Dynamic lifecycle: `PollForUpdate` returning false does not trigger
    reload/upload; returning true triggers `Load`/`Commit`; destructor invokes
    `OnTextureObjectDestroyed` once.
  - `PrepareFrame` is called once per `CommitResources` when a resolver is
    installed and is a no-op otherwise.
  - Regression: stock asset UV, UDIM, and existing dynamic UV textures behave
    as before.
- `testHdStProcTextureResolver` (`pxr/imaging/hdSt/testenv/`): timecode
  formatting, SMPTE bar layout/colors, deterministic fixed-time output,
  resolver claim/decline, dynamic `PollForUpdate` updates, default
  installation by `HdStRenderDelegate`, and direct-registry null default.
- `testUsdviewDynamicTexture` (`pxr/usdImaging/bin/testusdview/testenv/`):
  loads `smpteBars.usda` in usdview, verifies distinct visible SMPTE bars, and
  verifies the running timecode changes across frames.
- Manual confirmation in a build of this branch:
  `usdview pxr/usdImaging/bin/testusdview/testenv/testUsdviewDynamicTexture/smpteBars.usda`
- Build/verification: OpenUSD 0.27.2 built with `PXR_BUILD_TESTS=ON` and
  `usdview` enabled in the `llm-work` environment at `/Users/domenico/usd-video-pr`;
  all three CTests above pass (`ctest -R
  '^(testHdStDynamicTextureHooks|testHdStProcTextureResolver|testUsdviewDynamicTexture)$'`).

## Out of scope

No media codecs, platform frameworks, backplate/depth/alpha hdsi changes,
schema additions, scheduler/session contracts, or project-specific
plugin/provider code. The built-in SMPTE bars/timecode provider is deliberately
an optional, cherry-pickable demonstration vertical.
