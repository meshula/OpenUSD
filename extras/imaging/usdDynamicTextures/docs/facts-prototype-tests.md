# Facts

## f-dyntex-prototype-tests
- category: integration
- tags: dyntex,tests,stress,regression
- about: t-proto-tests

Completed t-proto-tests: docs/prototype-tests.md documents 7 CTest targets passing: plugin probe, contract header smoke, contract scaffold smoke, scheduler smoke (86 checks), synthetic providers smoke (70+ checks incl timecode font/pattern/multipane/async/live), hdSt wiring smoke (H1-H5 resolver/material/lifecycle/lease cleanup), prototype stress tests (composite Color+Depth required/optional child readiness/lease release once; 1000-iteration rapid scrub/backpressure lease accounting; 200-iteration flush/budget stress; 1000-frame threaded live camera callback stress; stock regressions static UV asset id/UDIM type/explicit HdStTextureIdentifier/Ptex id hash/legacy dynamic UV commit). Added CompositeTextureSource.h/cpp implementing scheduler spec §7.2 aggregate capabilities/hints/readiness/generation/multi-plane leases/child lease release token/callbacks; compiled into plugin. Tests folded back scheduler target-change prefetch fix and hdSt ABI feature-define requirement; GPU zero-copy and Ptex SDR material test limitations documented.
