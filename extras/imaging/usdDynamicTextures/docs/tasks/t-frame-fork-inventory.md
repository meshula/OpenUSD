# Inventory fork video/backplate core changes vs stock hdSt 0.27.2

## Goal
Classify every fork change in /Users/domenico/lab/crucible/usd-video/OpenUSD by whether it belongs to the idealized dynamic texture contract, a stock-USD integration hook, or a feature-specific/upstream concern.

## Scope
Fork `hdStVideoTexture` plugins, hdSt/hgiMetal hooks, hdsi backplate changes, schema edits, engine/sceneGlobals changes, tests/tools. Compare with copied stock 0.27.2 hdSt.

## Deliverable
Updated `docs/fork-big-picture.md` with accurate file/line/behavior mapping and accepted/rejected reuse notes.

## Exit
Each fork component is assigned to contract, provider, consumer, or upstream bucket; big-picture design inputs are explicit.
