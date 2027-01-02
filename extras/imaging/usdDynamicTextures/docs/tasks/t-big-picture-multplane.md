# Design coherent multi-plane (color/alpha/depth) leases and readiness composition

## Goal
Specify multi-plane frame identity/PTS coherence, per-plane optionality/readiness, composite provider synchronization, aggregate hints, lease release across planes, and failure policy for backplate alpha/depth and packed textures.

## Scope
Design + test provider with synthetic multi-plane source; no backplate core edits.

## Exit
Backplate and procedural/consumer tasks can rely on a precise multi-plane contract.
