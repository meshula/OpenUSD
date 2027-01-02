# USD Dynamic Textures (Storm/HdSt exploration)

An exploration workspace for an idealized **dynamic/streaming texture contract** for OpenUSD's Storm (`hdSt`) renderer.

The contract is intended to cover:

- hardware video decode with zero-copy GPU surfaces (AVFoundation/VideoToolbox/Metal first),
- procedural texture generators (GPU or CPU, deterministic or realtime),
- live camera / capture inputs (latest-frame semantics, ring buffers, staleness),
- multi-plane sources such as color + alpha + depth sharing timing and frame identity,
- readiness-driven scheduling rather than an unconditional `IsAlwaysDirty()` texture contract,
- advisory latency, preroll, lookahead, and cache-budget hints.

## Provenance

`pxr/imaging/hdSt` is copied verbatim from the project's pinned **OpenUSD 0.27.2** source tree:

- Source: `/Users/domenico/lab/USD` (commit `8cf766887`, OpenUSD 0.27.2)
- Copy date: 2026-12-30
- Purpose: a working copy to explore a stock-USD-compatible dynamic texture extension point.

The `/Users/domenico/lab/crucible/usd-video/OpenUSD` fork is **reference material**, not the baseline. It demonstrates the feature pressure (video texture playback, alpha/depth backplates, zero-copy frame ingestion, bounds/resolution hints) that the contract should satisfy more cleanly.

## Layout

```text
CMakeLists.txt                  # out-of-tree plugin build against live OpenUSD 0.27.2
include/usdDynamicTextures/     # public contract API headers (DynamicTextureContract.h etc.)
src/contract/                   # contract header compile/behavior smoke test
src/plugin/                     # plugin library sources (staged loader probe now)
plugin/plugInfo.json.in         # configured to build/install resource layout
scripts/build.sh                # configure, build, stage, probe, install, probe-staged
scripts/deploy.sh               # copy staged plugin over live prefix, optional probe
scripts/probe_plugin.py         # Plug.Registry load + TfType registration probe
docs/
  build-and-deploy.md           # live-prefix build/copy/iterate workflow
  dynamic-texture-contract.md   # idealized contract, state machine, scheduling, HdSt integration
  prototype-scaffold.md         # contract subpackage layout + scaffold status
  scheduler-spec.md             # normative readiness/generation scheduler, fallback, composite spec
  scheduler-implementation.md   # scheduler implementation + test coverage notes
  synthetic-providers.md        # timecode bitmap font, pattern, multi-plane, async, image-sequence, live-camera providers
  file-video-provider.md        # AVFoundation/VideoToolbox file-video provider, zero-copy CVPixelBuffer/IOSurface leases, CPU fallback
  video-storm-integration.md     # H6 HgiMetal IOSurface import, Storm GPU/CPU streaming playback + tests/perf
  usdview-host-bridge.md         # opt-in stock usdview/usdrecord host session/resolver/stage-time bridge + sample scene
  legacy-video-compat.md         # stock UsdUVTexture/BackPlateAPI.image legacy video paths, samples, and shader fix
  prototype-tests.md            # full 9-test CTest matrix, composite source, stress/regression coverage
  pr-to-pixar.md                # upstream PR scope, evidence, and subproject gating
  pr-to-pixar-pr-description.md # upstream PR body: API docs, lifecycle, defaults, test plan
  hdst-integration-map.md       # contract->hdSt mapping, minimal upstream hooks, prototype plan
  hdst-wiring-implementation.md # implemented hooks, HdStSession adapter, lifecycle test notes
  requirements-matrix.md        # normative DYN-REQ-001..022 + scenario matrix
  fork-inventory.md             # fork changes classified vs stock hdSt 0.27.2
  hdst-baseline-map.md          # stock texture lifecycle, dirtying, Hgi capabilities, missing hooks
  fork-big-picture.md           # mapping fork features onto the contract
  project-plan.todo             # todo9 batch plan
  tasks/                        # task ropes
pxr/imaging/hdSt/               # working copy of stock OpenUSD 0.27.2 hdSt
.todo.db9                       # todo9 project tracking (local working database)
```

## Build and deploy (live install)

The live prefix is `/Users/domenico/usd-261029` (override with `USD_ROOT`).

```sh
scripts/build.sh                # build + ctest + install into build/stage + probe
scripts/deploy.sh --check       # copy over ~/usd-261029 and verify Plug load
```

The current scaffold registers a harmless passthrough Hydra scene-index probe,
`HdDynamicTextureProbeSceneIndexPlugin`, so plugin discovery, resource layout,
RPATHs, and staged-over-live copying are exercised before contract code lands.
The probe plugin is already staged into `~/usd-261029/plugin/usd/` as the
baseline deployment check.

## Tracking

The local `.todo9` store (created with `todo9 init`) holds the project graph and design facts for this exploration:

```sh
todo9 list --compact
todo9 next
todo9 show p-dyntex
```

- `ffmpeg-video-provider.md`: optional FFmpeg/libav file-video provider alternative.
