# Wire contract into hdSt texture object and material provider resolution behind minimal hook

## Goal
Integrate contract with copied hdSt: route requested texture sources to streaming texture object, keep last ready generation, commit only on generation/critical state change, sample planes, release leases after GPU completion, and keep static texture path untouched.

## Scope
Minimal generic hooks in copied hdSt; no video-specific logic.

## Exit
Demo/test scene or harness renders a procedural/synthetic streaming texture through Storm and shows no per-frame recommit when unchanged.
