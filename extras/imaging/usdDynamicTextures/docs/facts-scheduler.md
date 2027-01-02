# Facts

## f-dyntex-scheduler-spec
- category: architecture
- tags: dyntex,scheduler,readiness,composite
- about: t-contract-scheduler

Normative scheduler spec in docs/scheduler-spec.md: per-session scheduler with SourceUseState + ConsumerHandle state; sources own decode/ring resources and report Readiness (Unavailable/Idle/Prerolling/Pending/Ready/Stale/Failed) + monotonic generation; commit decision table binds only on new usable generation or visible fallback transition, HoldPrevious/NoChange cause no Storm dirty; swap policy (HoldLastReady/FallbackImmediately/HoldThenFallback/Fail) + live stale tolerance; request planning uses latency/preroll/seek/lookahead hints (advisory) with lead=max(latency.safe, preroll) and coalescing/budgets/Flush epochs; read-only callbacks queued, no render-thread blocking; multi-plane composite aggregates required/optional plane readiness, per-plane completions, coherent frameTime/range/generation, max/sum hint aggregation, all-child lease release once; 13 test vectors specified. Guardrail added to dynamic-texture-contract.md for UsdMedia/MediaAPI separation (no parallel USD schema, authored semantics stay in USD, parameters/hints runtime-only, SourceKind provider taxonomy).
