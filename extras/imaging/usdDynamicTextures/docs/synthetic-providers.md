# Synthetic providers

Task: `t-proto-synthetic-providers`.
Headers: `include/usdDynamicTextures/SyntheticProviders.h`
Implementation: `src/contract/SyntheticProviders.cpp`
Tests: `src/contract/SyntheticProvidersSmokeTests.cpp`
(`dyntex_synthetic_providers_smoke`).

`RegisterSyntheticProviders(DynamicTextureRegistry&)` registers six providers:

| Provider key | Source class | Behavior |
|---|---|---|
| `proc-timecode` | `TimecodeProceduralSource` | Deterministic RGB timecode texture; synthetic `HH:MM:SS:FF` rendered with an **8x8 bitmap digit/colon font** (digits 0-9, colon, space, dash; RGBA8 CPU payload, auto width `11*8*scale + 2*padding`, auto height `8*scale + 2*padding`; options `frameRate`/`fps`, `scale`, `padding`, `width`, `height`). |
| `proc-pattern` | `PatternProceduralSource` | Deterministic gradient/checker texture; options `mode` (`gradient`\|`checker`), width, height, fps; content phase advances with frame index. |
| `proc-multipane` | `MultiPlaneProceduralSource` | Deterministic coherent Color (RGBA8) + Alpha (R8) + Depth (R8) CPU planes per lease, shared generation/time/validRange; tests multi-plane contract. |
| `proc-async` | `AsyncProceduralSource` | Controllable async provider: `Prefetch` moves to Pending; test/host calls `CompletePendingFrame()` to produce a Ready GPU-shaped payload with `GpuCompletion{NativeFence, Hgi}` and lease; `Fail(reason)` exercises failed-source/fallback; `Reset()`. Exercises ready/pending/preroll/stale/fail/fence paths without real GPU. |
| `image-sequence` | `ImageSequenceSource` | Deterministic frame-indexed sequence (`frameCount`, `frameRate`/`fps`, width, height); exact frame time `frame/fps`, monotonic generation on frame change, Unavailable outside sequence range. |
| `live-camera` | `LiveCameraSource` | Latest-frame-only realtime source; `PushFrame(captureTime, seed)` increments generation and invokes subscribers; Ready when capture matches request, Stale otherwise (staleness governed by `staleToleranceSeconds` + scheduler fallback stale budget). |

## Timecode formatting/rendering API

```cpp
std::string FormatTimecode(double seconds, double frameRate,
                           uint64_t *frameOut = nullptr);
std::vector<uint8_t> RenderTimecodeRgba(double seconds,
    const TimecodeFontOptions &options, uint32_t *outWidth = nullptr,
    uint32_t *outHeight = nullptr, std::string *outText = nullptr,
    uint64_t *outFrame = nullptr);
```

- `frame = floor(max(0, seconds) * frameRate + 1e-6)`, `FF = frame % fpsInt`,
  `SS/MM/HH` derived from whole seconds, 24h wrap; e.g. 24fps: 0 -> `00:00:00:00`,
  0.5 -> `00:00:00:12`, 1.5 -> `00:00:01:12`, 3661.25 -> `01:01:01:06`.
- 8x8 bitmap font rows bit 7 = leftmost, row 0 = top; each glyph pixel expanded
  by `scale`; centered in resolved frame; background/fill colors configurable
  via `TimecodeFontOptions`.

## Provider parameters

Parameters are `VtValue` entries in `SourceOpenRequest.parameters`; invalid
positive-dimension/fps/frameCount/mode etc. produce `SourceOpenFailed` diagnostic.

- Timecode: `frameRate` or `fps`, `scale`, `padding`, `width`, `height`
- Pattern: `frameRate`/`fps`, `width`, `height`, `mode` `"gradient"`/`"checker"`
- Multi-plane: `frameRate`/`fps`, `width`, `height`
- Async: `frameRate`/`fps`, `width`, `height`
- Image sequence: `frameRate`/`fps`, `frameCount`/`frames`, `width`, `height`
- Live camera: `frameRate`/`fps`, `staleToleranceSeconds`, `width`, `height`

## Verification

`dyntex_synthetic_providers_smoke` covers registry resolution, invalid parameter
diagnostics, timecode formatting/deterministic rendering (foreground glyph
pixels, frame 0 vs 12/36 differences), scheduler bind/generation/no-change
with timecode source, pattern gradient/checker frame changes, image sequence
frame timing/out-of-range, live camera Idle/PushFrame/callback/Ready/Stale
acceptance+rejection, multi-plane color+alpha+depth lease sizes/generations,
and async pending/hold/fake-GPU-fence bind/retirement/failure-hold paths.
