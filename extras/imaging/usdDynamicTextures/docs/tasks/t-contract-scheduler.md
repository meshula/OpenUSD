# Specify readiness/generation scheduler, fallback, preroll/latency, multi-plane composite

## Goal
Define scheduler behavior per render session: target time propagation, request lead from hints, exact vs live mode, seek/flush/epoch coalescing, fallback/hold-last-ready, generation invalidation rules replacing IsAlwaysDirty, composite aggregate readiness, latency/late diagnostics.

## Scope
Deterministic state machine and algorithms, including corner cases (rapid scrub, pending while old frame visible, stale tolerance, multiple views). No implementation.

## Deliverable
`docs/dynamic-texture-contract.md` scheduler/readiness section with state table/algorithms and test vectors.

## Exit
No per-frame unconditional recommit path remains; each transition and invalidation trigger is specified and testable.
