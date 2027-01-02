# Author contract types/API for sources, requests, readiness, hints, leases

## Goal
Define normalized C++ types and interfaces for source/provider registry, capabilities, time/range, readiness state, latency/preroll/cache hints, acquire/prefetch, frame leases, plane payloads, completion fences, callbacks, diagnostics.

## Scope
Header-level API design and lifecycle/threading rules; no backend decode implementation.

## Exit
`docs/dynamic-texture-contract.md` API section is implementable; terms match across scheduler/HdSt/provider tasks.
