# Prototype scaffold decision and layout

Task: `t-proto-header`.

## Decision: contract subpackage, not core hdSt sources

The contract lives in the plugin package's public `include/usdDynamicTextures/`
headers and platform-neutral `src/contract/` sources, not copied inside
`pxr/imaging/hdSt`. This keeps:

- contract headers usable by plugin code, synthetic providers and unit tests
  without dragging in HdSt/Hgi renderer dependencies;
- the copied `pxr/imaging/hdSt` tree as the clean stock 0.27.2 baseline for
  later hook work (`t-proto-hdst-wiring`);
- the out-of-tree plugin build (`scripts/build.sh`) able to stage/deploy over
  the live OpenUSD prefix.

## Scaffold contents

- Public headers:
  - `include/usdDynamicTextures/Api.h`
  - `include/usdDynamicTextures/DynamicTextureTypes.h`
  - `include/usdDynamicTextures/DynamicTextureSource.h`
  - `include/usdDynamicTextures/DynamicTextureScheduler.h` (scheduler interface
    + config/decision/stats types; concrete scheduler implementation follows in
    `t-proto-scheduler-impl`)
  - `include/usdDynamicTextures/DynamicTextureContract.h`
- Sources:
  - `src/contract/DynamicTextureRegistry.cpp` — session-scoped
    `DynamicTextureRegistry` implementation (`CreateDynamicTextureRegistry`),
    provider registration/unregistration/replacement, last-registered provider
    precedence, explicit `SourceMissing` / `SourceOpenFailed` diagnostics.
  - `src/contract/ContractHeaderSmoke.cpp` — header/value-semantics smoke test
    (time/range/hints/planes/lease/lifetime).
  - `src/contract/ContractScaffoldSmoke.cpp` — links the plugin/contract
    library; verifies registry factory/provider resolution/diagnostics and
    scheduler header type compilation.
- Build wiring:
  - `DynamicTextureRegistry.cpp` compiled into `hdStDynamicTextures` plugin
    library.
  - CTest `dyntex_contract_scaffold_smoke` links the plugin target and runs
    against the build-tree dylib.

## Not yet implemented (owned by next tasks)

- `CreateDynamicTextureScheduler(...)` concrete implementation, scheduler state
  machine, readiness/generation/fallback/composite behavior
  (`t-proto-scheduler-impl`).
- Synthetic procedural/image-sequence/live providers
  (`t-proto-synthetic-providers`).
- hdSt hook wiring/resolver/material integration and copied-hdSt patch
  (`t-proto-hdst-wiring`).
- Test suite covering scheduler/provider/hdSt stress cases (`t-proto-tests`).
