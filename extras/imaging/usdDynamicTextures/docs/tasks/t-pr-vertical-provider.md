# Add built-in SMPTE bars + running timecode procedural texture provider

## Goal
Implement a small, dependency-free hdSt dynamic texture provider that claims
`proc-smpte://` material texture paths and renders 75% SMPTE color bars with a
running 8x8 bitmap `HH:MM:SS:FF` timecode overlay (optional fixed time for
deterministic tests). Uses only the new generic resolver and dynamic UV
texture lifecycle hooks; no scheduler/session/video infrastructure.

## Exit
Provider code builds in hdSt; deterministic render/formatting unit coverage
passes; commit is self-contained for cherry-picking.

## Done
Implemented `pxr/imaging/hdSt/procTextureResolver.{h,cpp}` (private hdSt
provider) + `testHdStProcTextureResolver` CTest; commit `7892a64fe` on PR
branch. Claims `proc-smpte://` paths, renders 75% SMPTE bars with bitmap
timecode overlay, supports `fps/frameRate`, `width`, `height`, `scale`,
`padding`, fixed `time`, and `timecode/showTimecode`; wall-clock default or
injected test clock; vertical orientation corrected for Hgi/Storm upload.
