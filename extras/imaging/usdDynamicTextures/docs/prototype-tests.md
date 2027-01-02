# Prototype unit/stress/regression tests

Task: `t-proto-tests`.

Run all tests:

```sh
cd ~/lab/crucible/usd-dynamic-textures
./scripts/build.sh      # configure/build/install + 9 CTests + staged probe
# or only tests:
ctest --test-dir build --output-on-failure
```

Tests require the hooked `hdSt` library/headers in `/Users/domenico/usd-261029`
(patched via `patches/hdst-dynamic-texture-hooks.patch`; see
`docs/hdst-wiring-implementation.md`). Wiring/stress tests set
`PXR_PLUGINPATH_NAME=$USD_ROOT/plugin/usd` for SDR/glslfx plugin discovery and
`DYLD_LIBRARY_PATH` for the staged plugin/build libs.

## CTest targets (9/9 pass)

| Test | Source | Coverage |
|---|---|---|
| `dyntex_plugin_probe` | `scripts/probe_plugin.py` | Plug.Registry discovery/load + TfType registration |
| `dyntex_contract_header_smoke` | `src/contract/ContractHeaderSmoke.cpp` | Contract value semantics: time/range, hints, plane masks, CPU payload, move-only lease/idempotent release, SourceKey use identity, readiness states |
| `dyntex_contract_scaffold_smoke` | `src/contract/ContractScaffoldSmoke.cpp` | Registry factory, provider resolution precedence/failure/diagnostics, scheduler header types |
| `dyntex_scheduler_smoke` | `src/contract/SchedulerSmokeTests.cpp` | 86 checks: bind/no-change/same-gen no extra TryAcquire, retirement, pending hold/recovery, fallback once, HoldThenFallback timeout, FallbackImmediately, Fail policy, latency/preroll/lookahead prefetch, coalescing/budget/urgency drop, preroll miss/late, stale live budget, required/optional planes, multi-view isolation/callbacks, flush/epoch |
| `dyntex_synthetic_providers_smoke` | `src/contract/SyntheticProvidersSmokeTests.cpp` | 70+ checks: timecode formatting/8x8 bitmap font rendering/determinism, scheduler timecode bind/frame advance/no-change, pattern gradient/checker, image sequence frame-time/out-of-range, live camera Idle/PushFrame/callback/Ready/Stale accept/reject, multipane Color+Alpha+Depth, async pending/complete fake GPU fence/retirement/failure-hold |
| `dyntex_file_video_provider_smoke` | `src/contract/FileVideoProviderSmokeTests.cpp` | File-video provider: explicit/extension resolution, H.264 4:2:0 and ProRes 4:2:2 native zero-copy CVPixelBuffer/IOSurface leases and plane metadata, scheduler playback/no-change/lookahead/target advance/scrub flush, held-lease surface lifetime across cache eviction, CPU RGBA fallback, out-of-range fallback/recovery, independent same-file sources, non-blocking render path |
| `dyntex_hdst_wiring_smoke` | `src/contract/HdStWiringSmokeTests.cpp` | H1-H5 hooks: resolver setter/getter + unknown decline, H2 material network `UsdUVTexture` descriptor resolution, H3/H4/H5 HdSt_TextureHandleRegistry CPU commit lifecycle: create 88x8 Hgi texture, generation bind/no-change/frame advance/lease retirement, destructor cleanup/outstanding 0, clean Tf errors |
| `dyntex_video_storm_smoke` | `src/contract/VideoStormSmokeTests.cpp` | H6 HgiMetal IOSurface import + plugin GPU YCbCr->RGBA compute bridge; direct adapter GPU zero-copy commit/advance/lease release; full `UsdImagingGLEngine` Storm render for GPU and CPU fallback with fallback-while-pending, hold-last-ready under artificial decode delay, camera-tumble no-rebind/no-prefetch, frame-advance AOV change, rapid scrub final-frame/lease bound, teardown leases zero; perf/latency stats |
| `dyntex_prototype_stress_tests` | `src/contract/PrototypeStressTests.cpp` | Composite required/optional children, coherent Color+Depth lease, child lease release exactly once, required failure blocks/optional failure ignored; 1000-iteration rapid scrub/backpressure with transient pending/failed and lease accounting invariants; 200-iteration budget/flush stress; threaded live-camera callback stress (1000 pushes concurrent with scheduler loop, outstanding 0); stock hdSt regressions: static UV asset id, UDIM id/type, explicit HdStTextureIdentifier parameter, Ptex identifier clone/hash, legacy dynamic UV implementation commit |

## Composite source added during tests

`include/usdDynamicTextures/CompositeTextureSource.h` +
`src/contract/CompositeTextureSource.cpp` implement the scheduler spec's
composite provider: required/optional children, aggregate capabilities/hints
(latency max, budgets sum), aggregate readiness (required dominates, optional
ignored, valid-range intersection, Failed/Unavailable/Pending/Prerolling/Idle/
Stale/Ready precedence), coherent multi-plane lease copying, a monotonic
aggregate generation keyed on child generation/role/state/frameTime, and a
`CompositeLeaseToken` that releases all child leases exactly once. Composite
child subscriptions forward to composite subscribers and cleanup on
destruction.

## Findings folded back

- Scheduler `PrepareFrame` now prefetches the current target when the target
  changes or the committed lease's `validRange` does not cover the new target
  (found by async target-advance test), not only when uncommitted/fallback.
- Out-of-tree consumers of patched hdSt must compile with the USD feature
  defines (`PXR_GL_SUPPORT_ENABLED`, `PXR_MATERIALX_SUPPORT_ENABLED`,
  `PXR_METAL_SUPPORT_ENABLED`, `PXR_OIIO_PLUGIN_ENABLED`) to match
  `HdStResourceRegistry` header ABI; wired in root CMake for plugin + tests.
- GPU zero-copy/texture import + completion fence remains a deferred
  backend/video task (CPU upload path tested here); Ptex material-network SDR
  node isn't shipped in the headless usdShaders resource set, so Ptex regression
  covers identifier public API/hash and stock material dispatch code remains
  untouched for Ptex paths.
