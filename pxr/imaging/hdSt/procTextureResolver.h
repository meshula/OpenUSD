//
// Copyright 2026 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//
#ifndef PXR_IMAGING_HD_ST_PROC_TEXTURE_RESOLVER_H
#define PXR_IMAGING_HD_ST_PROC_TEXTURE_RESOLVER_H

#include "pxr/pxr.h"
#include "pxr/imaging/hdSt/api.h"
#include "pxr/imaging/hdSt/dynamicTextureResolver.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE

/// Parameters for the built-in procedural SMPTE bars/test pattern texture.
///
/// Query parameters accepted in a `proc-smpte://` texture path:
/// - `fps`/`frameRate`: frame rate for timecode (default 24)
/// - `width`, `height`: texture dimensions (default 640x360)
/// - `scale`: bitmap glyph scale (default 4)
/// - `padding`: timecode box padding in texels (default 12)
/// - `time`: fixed time in seconds for deterministic/static output;
///   when absent, elapsed wall-clock time drives the running timecode
/// - `timecode`/`showTimecode`: `0`/`1` to hide/show the timecode overlay
///
/// Example: `proc-smpte://bars?fps=24&width=640&height=360`
struct HdStProcTextureParams
{
    uint32_t width = 640;
    uint32_t height = 360;
    double frameRate = 24.0;
    uint32_t scale = 4;
    uint32_t padding = 12;
    bool showTimecode = true;
};

/// Render an 8x8 bitmap timecode string for the given time and frame rate.
HDST_API
std::string HdStProcTextureFormatTimecode(
    double seconds,
    double frameRate,
    uint64_t *frameOut = nullptr);

/// Render SMPTE color bars with a centered bitmap timecode overlay as RGBA8.
HDST_API
std::vector<uint8_t> HdStProcTextureRenderRgba(
    const HdStProcTextureParams &params,
    double seconds,
    uint32_t *outWidth = nullptr,
    uint32_t *outHeight = nullptr,
    std::string *outText = nullptr,
    uint64_t *outFrame = nullptr);

using HdStProcTextureClock = std::function<double()>;

/// Create the built-in procedural texture resolver for `proc-smpte://` paths.
///
/// When \p clock is empty, elapsed steady-clock seconds since resolver creation
/// are used. Supplying a clock is useful for deterministic tests.
HDST_API
std::shared_ptr<HdStDynamicTextureResolver> HdStCreateProcTextureResolver(
    HdStProcTextureClock clock = {});

PXR_NAMESPACE_CLOSE_SCOPE

#endif // PXR_IMAGING_HD_ST_PROC_TEXTURE_RESOLVER_H
