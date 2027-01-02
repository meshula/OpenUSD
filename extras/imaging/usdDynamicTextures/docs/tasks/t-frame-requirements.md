# Requirements and scenario matrix for streaming/dynamic textures

## Goal
Turn the brainstorm into concrete requirements for hardware video decode, procedural generators, and live camera inputs, with shared semantics for readiness, generations, latency/preroll hints, zero-copy ownership/fences, multi-view/multi-stage isolation, and offline determinism.

## Scope
Contract-level requirements and failure/fallback policies. No implementation.

## Deliverable
`docs/dynamic-texture-contract.md` refined with requirement IDs and scenario matrix; facts recorded for decisions/non-goals.

## Exit
Ambiguities about time, blocking, readiness, hints, and lease lifetime are resolved or listed as open questions for review.
