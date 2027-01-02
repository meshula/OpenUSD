# Implement scheduler/readiness/generation coordination and completion primitives

## Goal
Implement per-session scheduler and dynamic texture state: hint-based prefetch/preroll leads, TryAcquire readiness reporting, generation transition notifications, hold/fallback policies, flush/seek epochs, completion/fence release handling, diagnostics counters.

## Scope
Deterministic logic testable with fake clocks and no real GPU.

## Exit
Unit tests cover state machine, coalescing, fallback, multi-consumer/multi-view, and generation/invalidation rules.
