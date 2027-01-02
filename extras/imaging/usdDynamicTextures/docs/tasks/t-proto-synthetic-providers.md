# Implement synthetic procedural, image-sequence, and fake live-camera providers

## Goal
Build providers exercising sync CPU, async GPU-like (fence), deterministic image sequence, and latest-frame live-source paths, including multi-plane fake depth/alpha where useful.

## Scope
Synthetic/test providers only; no Apple frameworks required.

## Exit
Tests demonstrate ready/pending/preroll/stale/failed states, leases/fences, and zero-copy-style handoff semantics.
