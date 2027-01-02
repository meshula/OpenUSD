# Define PR-to-Pixar scope and package boundary

## Goal
Document and freeze the upstream contribution package: minimal generic hdSt hooks only (resolver, material-network dispatch, dynamic poll/destroy lifecycle, object getters, CommitResources PrepareFrame), excluding video/backplate/schema/project-specific code.

## Deliverable
`docs/pr-to-pixar.md`; staged OpenUSD branch `dynamic-texture-hook` patch; build evidence in `~/usd-video-pr`.

## Exit
Scope and exclusions are explicit and traceable to `docs/hdst-integration-map.md` and `docs/hdst-wiring-implementation.md`.
