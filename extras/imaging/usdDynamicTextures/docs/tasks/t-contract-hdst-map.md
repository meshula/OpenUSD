# Map contract onto hdSt texture object/material provider lifecycle and minimal upstream hooks

## Goal
Design the concrete HdSt integration: provider resolution in material network/asset path, streaming texture identifier/object state, non-blocking Load/TryAcquire, Commit/fence/lease release, material sampling of plane roles, render-time target injection, and minimal generic stock-USD hooks to propose upstream.

## Scope
Integration design against copied stock hdSt; do not embed video/backplate specifics in core.

## Deliverable
Integration section in `docs/dynamic-texture-contract.md` with touched files/hook diffs and stock-compatibility analysis.

## Exit
Prototype wiring task can proceed without architectural unknowns; upstream delta is explicitly bounded.
