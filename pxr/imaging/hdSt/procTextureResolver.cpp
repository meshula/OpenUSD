//
// Copyright 2026 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//
#include "pxr/imaging/hdSt/procTextureResolver.h"

#include "pxr/imaging/hdSt/dynamicUvTextureImplementation.h"
#include "pxr/imaging/hdSt/dynamicUvTextureObject.h"
#include "pxr/imaging/hdSt/subtextureIdentifier.h"
#include "pxr/imaging/hdSt/textureCpuData.h"
#include "pxr/imaging/hdSt/textureIdentifier.h"

#include "pxr/imaging/hgi/hgi.h"
#include "pxr/imaging/hgi/texture.h"

#include "pxr/base/gf/vec3i.h"
#include "pxr/base/tf/hash.h"
#include "pxr/base/tf/stringUtils.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE

namespace
{

constexpr const char *kProcScheme = "proc-smpte://";
constexpr double kFrameEps = 1e-6;

std::string
_ToLower(std::string s)
{
    for (char &c : s) {
        c = static_cast<char>(
            std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

double
_ClampSeconds(double seconds)
{
    if (!std::isfinite(seconds) || seconds <= 0.0) {
        return 0.0;
    }
    return seconds;
}

int64_t
_FrameForTime(double seconds, double frameRate)
{
    const double fps = frameRate > 0.0 ? frameRate : 1.0;
    const double t = _ClampSeconds(seconds);
    const double raw = std::floor(t * fps + kFrameEps);
    if (raw <= 0.0) {
        return 0;
    }
    const double maxFrame =
        double(std::numeric_limits<int64_t>::max() / 2);
    if (raw > maxFrame) {
        return static_cast<int64_t>(maxFrame);
    }
    return static_cast<int64_t>(raw);
}

// 8x8 bitmap glyphs: digits 0-9, colon, space, dash.
// Bit 7 is the leftmost pixel; row 0 is top.
const uint8_t *
_GetGlyph8x8(char c)
{
    static const uint8_t kDigits[10][8] = {
        { 0x3C, 0x66, 0x6E, 0x76, 0x66, 0x66, 0x3C, 0x00 }, // 0
        { 0x18, 0x38, 0x18, 0x18, 0x18, 0x18, 0x7E, 0x00 }, // 1
        { 0x3C, 0x66, 0x06, 0x1C, 0x30, 0x60, 0x7E, 0x00 }, // 2
        { 0x3C, 0x66, 0x06, 0x1C, 0x06, 0x66, 0x3C, 0x00 }, // 3
        { 0x0C, 0x1C, 0x3C, 0x6C, 0x7E, 0x0C, 0x0C, 0x00 }, // 4
        { 0x7E, 0x60, 0x7C, 0x06, 0x06, 0x66, 0x3C, 0x00 }, // 5
        { 0x3C, 0x60, 0x7C, 0x66, 0x66, 0x66, 0x3C, 0x00 }, // 6
        { 0x7E, 0x06, 0x0C, 0x18, 0x30, 0x30, 0x30, 0x00 }, // 7
        { 0x3C, 0x66, 0x66, 0x3C, 0x66, 0x66, 0x3C, 0x00 }, // 8
        { 0x3C, 0x66, 0x66, 0x3E, 0x06, 0x0C, 0x38, 0x00 }, // 9
    };
    static const uint8_t kColon[8] =
        { 0x00, 0x18, 0x18, 0x00, 0x18, 0x18, 0x00, 0x00 };
    static const uint8_t kSpace[8] =
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    static const uint8_t kDash[8] =
        { 0x00, 0x00, 0x00, 0x7E, 0x00, 0x00, 0x00, 0x00 };

    if (c >= '0' && c <= '9') {
        return kDigits[c - '0'];
    }
    if (c == ':') {
        return kColon;
    }
    if (c == '-') {
        return kDash;
    }
    return kSpace;
}

bool
_ParseDouble(const std::string &text, double *out)
{
    if (text.empty()) {
        return false;
    }
    char *end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || *end != '\0' || !std::isfinite(value)) {
        return false;
    }
    *out = value;
    return true;
}

bool
_ParseUInt(const std::string &text, uint32_t *out)
{
    if (text.empty()) {
        return false;
    }
    for (char c : text) {
        if (!std::isdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    char *end = nullptr;
    const unsigned long value = std::strtoul(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != '\0' ||
        value > std::numeric_limits<uint32_t>::max()) {
        return false;
    }
    *out = static_cast<uint32_t>(value);
    return true;
}

bool
_ParseBool(const std::string &text, bool *out)
{
    const std::string lower = _ToLower(text);
    if (lower == "1" || lower == "true" || lower == "yes" ||
        lower == "on") {
        *out = true;
        return true;
    }
    if (lower == "0" || lower == "false" || lower == "no" ||
        lower == "off") {
        *out = false;
        return true;
    }
    return false;
}

struct ProcTextureParsedPath
{
    HdStProcTextureParams params;
    bool fixedTime = false;
    double fixedTimeSeconds = 0.0;
};

bool
_ParseProcTexturePath(
    const std::string &filePath,
    ProcTextureParsedPath *parsed)
{
    if (filePath.rfind(kProcScheme, 0) != 0) {
        return false;
    }

    ProcTextureParsedPath result;
    const std::string::size_type queryPos = filePath.find('?');
    if (queryPos == std::string::npos) {
        *parsed = result;
        return true;
    }

    const std::string query = filePath.substr(queryPos + 1);
    std::string::size_type start = 0;
    while (start <= query.size()) {
        const std::string::size_type amp = query.find('&', start);
        const std::string pair = query.substr(
            start,
            amp == std::string::npos ? std::string::npos : amp - start);
        start = amp == std::string::npos
            ? query.size() + 1
            : amp + 1;
        if (pair.empty()) {
            continue;
        }
        const std::string::size_type eq = pair.find('=');
        const std::string key = _ToLower(pair.substr(0, eq));
        const std::string value = eq == std::string::npos
            ? std::string()
            : pair.substr(eq + 1);

        if (key == "fps" || key == "framerate") {
            double fps = 0.0;
            if (!_ParseDouble(value, &fps) || fps <= 0.0 || fps > 1000.0) {
                return false;
            }
            result.params.frameRate = fps;
        } else if (key == "width") {
            uint32_t width = 0;
            if (!_ParseUInt(value, &width) || width == 0 || width > 16384) {
                return false;
            }
            result.params.width = width;
        } else if (key == "height") {
            uint32_t height = 0;
            if (!_ParseUInt(value, &height) ||
                height == 0 || height > 16384) {
                return false;
            }
            result.params.height = height;
        } else if (key == "scale") {
            uint32_t scale = 0;
            if (!_ParseUInt(value, &scale) || scale == 0 || scale > 64) {
                return false;
            }
            result.params.scale = scale;
        } else if (key == "padding") {
            uint32_t padding = 0;
            if (!_ParseUInt(value, &padding) || padding > 4096) {
                return false;
            }
            result.params.padding = padding;
        } else if (key == "time") {
            double time = 0.0;
            if (!_ParseDouble(value, &time) || time < 0.0) {
                return false;
            }
            result.fixedTime = true;
            result.fixedTimeSeconds = time;
        } else if (key == "timecode" || key == "showtimecode") {
            bool show = true;
            if (!_ParseBool(value, &show)) {
                return false;
            }
            result.params.showTimecode = show;
        } else {
            // Ignore unknown parameters so future extensions and cache
            // busting query keys remain harmless.
        }
    }

    *parsed = result;
    return true;
}

class ProcTextureCpuData final : public HdStTextureCpuData
{
public:
    ProcTextureCpuData(
        uint32_t width,
        uint32_t height,
        std::vector<uint8_t> pixels)
      : _pixels(std::move(pixels))
    {
        // Hgi uploads the initial data with the first row at the bottom;
        // flip rows so the rendered image appears top-down in Storm/UsdUVTexture.
        if (height > 1u &&
            _pixels.size() == size_t(width) * size_t(height) * 4u) {
            const size_t rowBytes = size_t(width) * 4u;
            for (uint32_t y = 0; y < height / 2u; ++y) {
                const uint32_t other = height - 1u - y;
                std::swap_ranges(
                    _pixels.begin() + size_t(y) * rowBytes,
                    _pixels.begin() + size_t(y + 1u) * rowBytes,
                    _pixels.begin() + size_t(other) * rowBytes);
            }
        }

        _desc.usage = HgiTextureUsageBitsShaderRead;
        _desc.format = HgiFormatUNorm8Vec4;
        _desc.type = HgiTextureType2D;
        _desc.dimensions = GfVec3i(int(width), int(height), 1);
        _desc.layerCount = 1;
        _desc.mipLevels = 1;
        _desc.pixelsByteSize = _pixels.size();
        _desc.initialData = _pixels.data();
    }

    ~ProcTextureCpuData() override = default;

    const HgiTextureDesc &GetTextureDesc() const override
    {
        return _desc;
    }

    bool GetGenerateMipmaps() const override
    {
        return false;
    }

    bool IsValid() const override
    {
        return !_pixels.empty();
    }

private:
    HgiTextureDesc _desc;
    std::vector<uint8_t> _pixels;
};

struct ProcTextureState
{
    HdStProcTextureParams params;
    bool fixedTime = false;
    double fixedTimeSeconds = 0.0;
    std::shared_ptr<std::atomic<double>> currentTime;
    size_t hash = 0;

    std::atomic<int64_t> pendingFrame{-1};
    std::atomic<int64_t> committedFrame{-1};

    int64_t ComputeFrame() const
    {
        const double seconds = fixedTime
            ? fixedTimeSeconds
            : currentTime->load(std::memory_order_relaxed);
        return _FrameForTime(seconds, params.frameRate);
    }
};

class ProcTextureImplementation;

class ProcTextureSubtextureIdentifier final
    : public HdStDynamicUvSubtextureIdentifier
{
public:
    explicit ProcTextureSubtextureIdentifier(
        std::shared_ptr<ProcTextureState> state)
      : _state(std::move(state))
    {
    }

    std::unique_ptr<HdStSubtextureIdentifier> Clone() const override
    {
        return std::make_unique<ProcTextureSubtextureIdentifier>(_state);
    }

    HdStDynamicUvTextureImplementation *GetTextureImplementation() const
        override;

protected:
    ID _Hash() const override
    {
        return _state ? _state->hash : 0;
    }

private:
    friend class ProcTextureImplementation;
    std::shared_ptr<ProcTextureState> _state;
};

class ProcTextureImplementation final
    : public HdStDynamicUvTextureImplementation
{
public:
    void Load(HdStDynamicUvTextureObject *texture) override
    {
        auto state = _GetState(texture);
        if (!state) {
            return;
        }
        int64_t frame = state->pendingFrame.load(std::memory_order_relaxed);
        if (frame < 0) {
            frame = state->ComputeFrame();
        }
        const double seconds =
            double(frame) / std::max(1.0, state->params.frameRate);
        uint32_t width = 0;
        uint32_t height = 0;
        std::vector<uint8_t> pixels = HdStProcTextureRenderRgba(
            state->params, seconds, &width, &height);
        texture->SetCpuData(
            std::make_unique<ProcTextureCpuData>(
                width, height, std::move(pixels)));
    }

    void Commit(HdStDynamicUvTextureObject *texture) override
    {
        texture->DestroyTexture();
        if (HdStTextureCpuData * const cpuData = texture->GetCpuData()) {
            if (cpuData->IsValid()) {
                texture->CreateTexture(cpuData->GetTextureDesc());
            }
        }
        texture->SetCpuData(nullptr);

        auto state = _GetState(texture);
        if (state) {
            const int64_t frame =
                state->pendingFrame.load(std::memory_order_relaxed);
            if (frame >= 0) {
                state->committedFrame.store(
                    frame, std::memory_order_relaxed);
            }
        }
    }

    bool IsValid(const HdStDynamicUvTextureObject *texture) override
    {
        return bool(texture->GetTexture());
    }

    bool PollForUpdate(HdStDynamicUvTextureObject *texture) override
    {
        auto state = _GetState(texture);
        if (!state) {
            return false;
        }
        const int64_t frame = state->ComputeFrame();
        state->pendingFrame.store(frame, std::memory_order_relaxed);
        return frame != state->committedFrame.load(
            std::memory_order_relaxed);
    }

    void OnTextureObjectDestroyed(
        HdStDynamicUvTextureObject *texture) override
    {
        texture->SetCpuData(nullptr);
    }

private:
    static std::shared_ptr<ProcTextureState> _GetState(
        const HdStDynamicUvTextureObject *texture)
    {
        if (!texture) {
            return nullptr;
        }
        const HdStSubtextureIdentifier * const subId =
            texture->GetTextureIdentifier().GetSubtextureIdentifier();
        const auto * const procSubId =
            dynamic_cast<const ProcTextureSubtextureIdentifier *>(subId);
        return procSubId ? procSubId->_state : nullptr;
    }
};

ProcTextureImplementation &
_GetProcTextureImplementation()
{
    static ProcTextureImplementation implementation;
    return implementation;
}

HdStDynamicUvTextureImplementation *
ProcTextureSubtextureIdentifier::GetTextureImplementation() const
{
    return &_GetProcTextureImplementation();
}

class ProcTextureResolver final : public HdStDynamicTextureResolver
{
public:
    explicit ProcTextureResolver(HdStProcTextureClock clock)
      : _clock(std::move(clock))
      , _currentTime(std::make_shared<std::atomic<double>>(0.0))
    {
    }

    void PrepareFrame() override
    {
        if (_clock) {
            _currentTime->store(
                _clock(), std::memory_order_relaxed);
        }
    }

    bool ResolveTextureIdentifier(
        const std::string &filePath,
        const VtValue &fallback,
        HdStTextureIdentifier *outIdentifier) override
    {
        ProcTextureParsedPath parsed;
        if (!_ParseProcTexturePath(filePath, &parsed) || !outIdentifier) {
            return false;
        }

        std::shared_ptr<ProcTextureState> state;
        {
            std::lock_guard<std::mutex> lock(_statesMutex);
            auto it = _states.find(filePath);
            if (it != _states.end()) {
                state = it->second;
            } else {
                state = std::make_shared<ProcTextureState>();
                state->params = parsed.params;
                state->fixedTime = parsed.fixedTime;
                state->fixedTimeSeconds = parsed.fixedTimeSeconds;
                state->currentTime = _currentTime;
                state->hash = TfHash::Combine(
                    std::string("HdStProcTexture"),
                    filePath,
                    parsed.params.width,
                    parsed.params.height,
                    parsed.params.frameRate,
                    parsed.params.scale,
                    parsed.params.padding,
                    parsed.params.showTimecode);
                _states.emplace(filePath, state);
            }
        }

        *outIdentifier = HdStTextureIdentifier(
            TfToken(filePath),
            std::make_unique<ProcTextureSubtextureIdentifier>(state),
            fallback);
        return true;
    }

private:
    HdStProcTextureClock _clock;
    std::shared_ptr<std::atomic<double>> _currentTime;
    std::mutex _statesMutex;
    std::unordered_map<std::string, std::shared_ptr<ProcTextureState>>
        _states;
};

} // namespace

// ===========================================================================
// Timecode text/rendering
// ===========================================================================

std::string
HdStProcTextureFormatTimecode(
    double seconds,
    double frameRate,
    uint64_t *frameOut)
{
    const double fps = frameRate > 0.0 ? frameRate : 1.0;
    const uint64_t fpsInt =
        static_cast<uint64_t>(std::max(1L, std::lround(fps)));
    const double t = _ClampSeconds(seconds);
    const double rawFrame = std::floor(t * fps + kFrameEps);
    const uint64_t totalFrames = rawFrame <= 0.0
        ? 0
        : static_cast<uint64_t>(std::min(
              rawFrame,
              double(std::numeric_limits<uint64_t>::max() / 2)));
    if (frameOut) {
        *frameOut = totalFrames;
    }
    const uint64_t frames = totalFrames % fpsInt;
    const uint64_t totalSeconds = totalFrames / fpsInt;
    const uint64_t ss = totalSeconds % 60;
    const uint64_t mm = (totalSeconds / 60) % 60;
    const uint64_t hh = (totalSeconds / 3600) % 24;

    char buffer[64];
    std::snprintf(
        buffer, sizeof(buffer), "%02llu:%02llu:%02llu:%02llu",
        static_cast<unsigned long long>(hh),
        static_cast<unsigned long long>(mm),
        static_cast<unsigned long long>(ss),
        static_cast<unsigned long long>(frames));
    return std::string(buffer);
}

std::vector<uint8_t>
HdStProcTextureRenderRgba(
    const HdStProcTextureParams &params,
    double seconds,
    uint32_t *outWidth,
    uint32_t *outHeight,
    std::string *outText,
    uint64_t *outFrame)
{
    const uint32_t width = std::max<uint32_t>(1, params.width);
    const uint32_t height = std::max<uint32_t>(1, params.height);
    if (outWidth) {
        *outWidth = width;
    }
    if (outHeight) {
        *outHeight = height;
    }

    std::vector<uint8_t> pixels(
        size_t(width) * size_t(height) * 4u, 0u);

    // SMPTE 75% color bars: 7 vertical bars in upper 2/3, and a lower
    // reference strip with blue/black/magenta/black/cyan/black/gray.
    const uint32_t barsHeight = std::max<uint32_t>(
        1, (height * 2u) / 3u);
    static const uint8_t kTopColors[7][3] = {
        { 191, 191, 191 }, // gray
        { 191, 191,   0 }, // yellow
        {   0, 191, 191 }, // cyan
        {   0, 191,   0 }, // green
        { 191,   0, 191 }, // magenta
        { 191,   0,   0 }, // red
        {   0,   0, 191 }, // blue
    };
    static const uint8_t kBottomColors[7][3] = {
        {   0,   0, 191 }, // blue
        {   0,   0,   0 }, // black
        { 191,   0, 191 }, // magenta
        {   0,   0,   0 }, // black
        {   0, 191, 191 }, // cyan
        {   0,   0,   0 }, // black
        { 191, 191, 191 }, // gray
    };

    for (uint32_t bar = 0; bar < 7; ++bar) {
        const uint32_t x0 = (bar * width) / 7u;
        const uint32_t x1 = ((bar + 1u) * width) / 7u;
        for (uint32_t y = 0; y < height; ++y) {
            const uint8_t * const color = y < barsHeight
                ? kTopColors[bar]
                : kBottomColors[bar];
            for (uint32_t x = x0; x < x1; ++x) {
                const size_t i = (size_t(y) * width + x) * 4u;
                pixels[i + 0] = color[0];
                pixels[i + 1] = color[1];
                pixels[i + 2] = color[2];
                pixels[i + 3] = 255;
            }
        }
    }

    const std::string text =
        HdStProcTextureFormatTimecode(seconds, params.frameRate, outFrame);
    if (outText) {
        *outText = text;
    }

    if (params.showTimecode) {
        uint32_t scale = std::max<uint32_t>(1, params.scale);
        uint32_t padding = params.padding;
        const uint32_t textColumns = static_cast<uint32_t>(text.size());
        while (scale > 1u &&
               (textColumns * 8u * scale + 2u * padding > width ||
                8u * scale + 2u * padding > height)) {
            --scale;
        }
        while (padding > 0u &&
               (textColumns * 8u * scale + 2u * padding > width ||
                8u * scale + 2u * padding > height)) {
            --padding;
        }

        const int textWidth = int(textColumns) * 8 * int(scale);
        const int textHeight = 8 * int(scale);
        const int boxWidth = textWidth + 2 * int(padding);
        const int boxHeight = textHeight + 2 * int(padding);
        const int boxX = (int(width) - boxWidth) / 2;
        const int lowerBandHeight = int(height - barsHeight);
        const int boxY = std::max(
            0,
            int(barsHeight) + (lowerBandHeight - boxHeight) / 2);
        const int originX = boxX + int(padding);
        const int originY = boxY + int(padding);

        const int clipX0 = std::max(0, boxX);
        const int clipY0 = std::max(0, boxY);
        const int clipX1 = std::min(int(width), boxX + boxWidth);
        const int clipY1 = std::min(int(height), boxY + boxHeight);
        for (int y = clipY0; y < clipY1; ++y) {
            for (int x = clipX0; x < clipX1; ++x) {
                const size_t i = (size_t(y) * width + size_t(x)) * 4u;
                pixels[i + 0] = 0;
                pixels[i + 1] = 0;
                pixels[i + 2] = 0;
                pixels[i + 3] = 255;
            }
        }

        for (size_t ci = 0; ci < text.size(); ++ci) {
            const uint8_t * const glyph = _GetGlyph8x8(text[ci]);
            const int cellX = originX + int(ci) * 8 * int(scale);
            for (int row = 0; row < 8; ++row) {
                const uint8_t bits = glyph[row];
                for (int col = 0; col < 8; ++col) {
                    if (!(bits & (0x80u >> col))) {
                        continue;
                    }
                    for (uint32_t sy = 0; sy < scale; ++sy) {
                        const int py =
                            originY + row * int(scale) + int(sy);
                        if (py < 0 || py >= int(height)) {
                            continue;
                        }
                        for (uint32_t sx = 0; sx < scale; ++sx) {
                            const int px =
                                cellX + col * int(scale) + int(sx);
                            if (px < 0 || px >= int(width)) {
                                continue;
                            }
                            const size_t i =
                                (size_t(py) * width + size_t(px)) * 4u;
                            pixels[i + 0] = 255;
                            pixels[i + 1] = 255;
                            pixels[i + 2] = 255;
                            pixels[i + 3] = 255;
                        }
                    }
                }
            }
        }
    }

    return pixels;
}

std::shared_ptr<HdStDynamicTextureResolver>
HdStCreateProcTextureResolver(HdStProcTextureClock clock)
{
    if (!clock) {
        auto start = std::make_shared<std::chrono::steady_clock::time_point>(
            std::chrono::steady_clock::now());
        clock = [start]() {
            return std::chrono::duration<double>(
                std::chrono::steady_clock::now() - *start).count();
        };
    }
    return std::make_shared<ProcTextureResolver>(std::move(clock));
}

PXR_NAMESPACE_CLOSE_SCOPE
