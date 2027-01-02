//
// Copyright 2026
//
// Synthetic providers/implementations for the dynamic texture contract.
#include "usdDynamicTextures/SyntheticProviders.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <utility>

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

namespace {

constexpr double kEps = 1e-9;

class NoopLeaseToken final : public LeaseReleaseToken
{
public:
    void Release() noexcept override {}
};

std::shared_ptr<LeaseReleaseToken> MakeNoopToken()
{
    return std::make_shared<NoopLeaseToken>();
}

std::string ToLower(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return char(std::tolower(c)); });
    return value;
}

bool ContainsCI(const std::string &haystack, const std::string &needle)
{
    return ToLower(haystack).find(ToLower(needle)) != std::string::npos;
}

double ClampTarget(double target)
{
    if (!std::isfinite(target) || target < 0.0) {
        return 0.0;
    }
    return target;
}

uint64_t FrameIndexForTime(double target, double frameRate)
{
    const double fps = frameRate > 0.0 ? frameRate : 1.0;
    const double t = ClampTarget(target);
    const double frame = std::floor(t * fps + 1e-6);
    if (frame <= 0.0) {
        return 0;
    }
    if (frame >= double(std::numeric_limits<uint64_t>::max() / 2)) {
        return std::numeric_limits<uint64_t>::max() / 2;
    }
    return static_cast<uint64_t>(frame);
}

MediaRange ValidRangeForFrameTime(uint64_t frame, double frameRate)
{
    const double fps = frameRate > 0.0 ? frameRate : 1.0;
    MediaRange range;
    range.start = double(frame) / fps;
    range.end = double(frame + 1) / fps;
    return range;
}

PlanePayload MakeCpuRgbaPlane(
    uint32_t width,
    uint32_t height,
    std::shared_ptr<std::vector<uint8_t>> pixels,
    TextureOrigin origin = TextureOrigin::TopLeft)
{
    PlanePayload payload;
    payload.descriptor.role = PlaneRole::Color;
    payload.descriptor.format.layout = PlaneLayout::FourChannel;
    payload.descriptor.format.dataType = PlaneDataType::UNorm8;
    payload.descriptor.format.channelCount = 4;
    payload.descriptor.format.bitDepth = 8;
    payload.descriptor.format.colorSpace = ColorSpace::sRGB;
    payload.descriptor.format.origin = origin;
    payload.descriptor.dimensions = GfVec2i(int(width), int(height));

    CpuTexturePayload cpu;
    cpu.owner = pixels;
    cpu.data = pixels ? pixels->data() : nullptr;
    cpu.byteSize = pixels ? pixels->size() : 0;
    cpu.rowStrideBytes = size_t(width) * 4;
    payload.data = std::move(cpu);
    payload.completion.kind = CompletionKind::Immediate;
    return payload;
}

FrameLease MakeSinglePlaneLease(
    const SourceKey &key,
    double frameTime,
    const MediaRange &validRange,
    uint64_t generation,
    uint32_t width,
    uint32_t height,
    std::shared_ptr<std::vector<uint8_t>> pixels)
{
    FrameLease lease;
    lease.sourceKey = key;
    lease.frameTime = frameTime;
    lease.validRange = validRange;
    lease.generation = generation;
    lease.planes.push_back(MakeCpuRgbaPlane(width, height, std::move(pixels)));
    lease.releaseToken = MakeNoopToken();
    return lease;
}

PlanePayload MakeCpuSingleChannelPlane(
    PlaneRole role,
    uint32_t width,
    uint32_t height,
    std::shared_ptr<std::vector<uint8_t>> pixels,
    ColorSpace colorSpace,
    AlphaMode alphaMode)
{
    PlanePayload payload;
    payload.descriptor.role = role;
    payload.descriptor.format.layout = PlaneLayout::SingleChannel;
    payload.descriptor.format.dataType = PlaneDataType::UNorm8;
    payload.descriptor.format.channelCount = 1;
    payload.descriptor.format.bitDepth = 8;
    payload.descriptor.format.colorSpace = colorSpace;
    payload.descriptor.format.alphaMode = alphaMode;
    payload.descriptor.format.origin = TextureOrigin::TopLeft;
    payload.descriptor.dimensions = GfVec2i(int(width), int(height));

    CpuTexturePayload cpu;
    cpu.owner = pixels;
    cpu.data = pixels ? pixels->data() : nullptr;
    cpu.byteSize = pixels ? pixels->size() : 0;
    cpu.rowStrideBytes = size_t(width);
    payload.data = std::move(cpu);
    payload.completion.kind = CompletionKind::Immediate;
    return payload;
}

PlanePayload MakeSyntheticGpuPlane(
    uint32_t width,
    uint32_t height,
    uint64_t generation)
{
    PlanePayload payload;
    payload.descriptor.role = PlaneRole::Color;
    payload.descriptor.format.layout = PlaneLayout::FourChannel;
    payload.descriptor.format.dataType = PlaneDataType::UNorm8;
    payload.descriptor.format.channelCount = 4;
    payload.descriptor.format.bitDepth = 8;
    payload.descriptor.format.colorSpace = ColorSpace::sRGB;
    payload.descriptor.dimensions = GfVec2i(int(width), int(height));

    GpuTexturePayload gpu;
    gpu.backend = GpuBackend::Hgi;
    gpu.handleType = TfToken("SyntheticGpuTexture");
    gpu.handles.push_back(1000u + generation);
    gpu.deviceHandle = 42u;
    gpu.owner = std::make_shared<int>(1);
    gpu.zeroCopy = true;
    payload.data = std::move(gpu);
    payload.completion.kind = CompletionKind::NativeFence;
    payload.completion.backend = GpuBackend::Hgi;
    payload.completion.handle = 500u + generation;
    payload.completion.value = generation;
    return payload;
}

Readiness MakeReadyReadiness(
    double frameTime,
    const MediaRange &validRange,
    uint64_t generation)
{
    Readiness r;
    r.state = ReadinessState::Ready;
    r.frameTime = frameTime;
    r.validRange = validRange;
    r.generation = generation;
    return r;
}

void SetFailureDiagnostic(Diagnostic *diagnostic, const std::string &message)
{
    if (diagnostic) {
        diagnostic->code = DiagnosticCodes::SourceOpenFailed;
        diagnostic->message = message;
        diagnostic->error = true;
    }
}

bool GetStringParam(
    const SourceOpenRequest &request,
    const char *name,
    std::string *out)
{
    auto it = request.parameters.find(name);
    if (it == request.parameters.end()) {
        return false;
    }
    if (!it->second.IsHolding<std::string>()) {
        return false;
    }
    *out = it->second.UncheckedGet<std::string>();
    return true;
}

bool GetDoubleParam(
    const SourceOpenRequest &request,
    const char *name,
    double *out)
{
    auto it = request.parameters.find(name);
    if (it == request.parameters.end()) {
        return false;
    }
    const VtValue &v = it->second;
    if (v.IsHolding<double>()) {
        *out = v.UncheckedGet<double>();
        return true;
    }
    if (v.IsHolding<float>()) {
        *out = double(v.UncheckedGet<float>());
        return true;
    }
    if (v.IsHolding<int>()) {
        *out = double(v.UncheckedGet<int>());
        return true;
    }
    if (v.IsHolding<long>()) {
        *out = double(v.UncheckedGet<long>());
        return true;
    }
    return false;
}

bool GetUIntParam(
    const SourceOpenRequest &request,
    const char *name,
    uint32_t *out)
{
    double value = 0.0;
    if (!GetDoubleParam(request, name, &value) || value < 0.0 ||
        value > double(std::numeric_limits<uint32_t>::max())) {
        return false;
    }
    *out = static_cast<uint32_t>(std::llround(value));
    return true;
}

// 8x8 bitmap glyphs: digits 0-9, colon, space, dash.
// Bit 7 is the leftmost pixel; row 0 is top.
const uint8_t *GetGlyph8x8(char c)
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

uint32_t AutoTimecodeWidth(const TimecodeFontOptions &options)
{
    const uint32_t scale = std::max<uint32_t>(1, options.scale);
    const uint32_t pad = options.padding;
    // "HH:MM:SS:FF" is 11 characters.
    const uint32_t textWidth = 11u * 8u * scale;
    return options.width > 0 ? options.width : textWidth + pad * 2u;
}

uint32_t AutoTimecodeHeight(const TimecodeFontOptions &options)
{
    const uint32_t scale = std::max<uint32_t>(1, options.scale);
    const uint32_t pad = options.padding;
    const uint32_t textHeight = 8u * scale;
    return options.height > 0 ? options.height : textHeight + pad * 2u;
}

} // namespace

// ===========================================================================
// Timecode text/rendering
// ===========================================================================

std::string FormatTimecode(
    double seconds,
    double frameRate,
    uint64_t *frameOut)
{
    const double fps = frameRate > 0.0 ? frameRate : 1.0;
    const uint64_t fpsInt =
        static_cast<uint64_t>(std::max(1L, std::lround(fps)));
    const double t = ClampTarget(seconds);
    const double rawFrame = std::floor(t * fps + 1e-6);
    const uint64_t totalFrames = rawFrame <= 0.0
        ? 0
        : static_cast<uint64_t>(std::min(rawFrame,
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
    std::snprintf(buffer, sizeof(buffer), "%02llu:%02llu:%02llu:%02llu",
                  static_cast<unsigned long long>(hh),
                  static_cast<unsigned long long>(mm),
                  static_cast<unsigned long long>(ss),
                  static_cast<unsigned long long>(frames));
    return std::string(buffer);
}

std::vector<uint8_t> RenderTimecodeRgba(
    double seconds,
    const TimecodeFontOptions &options,
    uint32_t *outWidth,
    uint32_t *outHeight,
    std::string *outText,
    uint64_t *outFrame)
{
    const uint32_t width = AutoTimecodeWidth(options);
    const uint32_t height = AutoTimecodeHeight(options);
    if (outWidth) {
        *outWidth = width;
    }
    if (outHeight) {
        *outHeight = height;
    }

    std::vector<uint8_t> pixels(size_t(width) * size_t(height) * 4u);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t i = (size_t(y) * width + x) * 4u;
            pixels[i + 0] = options.background[0];
            pixels[i + 1] = options.background[1];
            pixels[i + 2] = options.background[2];
            pixels[i + 3] = options.background[3];
        }
    }

    const std::string text = FormatTimecode(seconds, options.frameRate, outFrame);
    if (outText) {
        *outText = text;
    }

    const uint32_t scale = std::max<uint32_t>(1, options.scale);
    const int textWidth = int(text.size()) * 8 * int(scale);
    const int textHeight = 8 * int(scale);
    const int originX = (int(width) - textWidth) / 2;
    const int originY = (int(height) - textHeight) / 2;

    for (size_t ci = 0; ci < text.size(); ++ci) {
        const uint8_t *glyph = GetGlyph8x8(text[ci]);
        const int cellX = originX + int(ci) * 8 * int(scale);
        for (int row = 0; row < 8; ++row) {
            const uint8_t bits = glyph[row];
            for (int col = 0; col < 8; ++col) {
                if (!(bits & (0x80u >> col))) {
                    continue;
                }
                for (uint32_t sy = 0; sy < scale; ++sy) {
                    const int py = originY + row * int(scale) + int(sy);
                    if (py < 0 || py >= int(height)) {
                        continue;
                    }
                    for (uint32_t sx = 0; sx < scale; ++sx) {
                        const int px = cellX + col * int(scale) + int(sx);
                        if (px < 0 || px >= int(width)) {
                            continue;
                        }
                        const size_t i = (size_t(py) * width + size_t(px)) * 4u;
                        pixels[i + 0] = options.foreground[0];
                        pixels[i + 1] = options.foreground[1];
                        pixels[i + 2] = options.foreground[2];
                        pixels[i + 3] = options.foreground[3];
                    }
                }
            }
        }
    }
    return pixels;
}

// ===========================================================================
// TimecodeProceduralSource
// ===========================================================================

TimecodeProceduralSource::TimecodeProceduralSource(
    SourceKey key,
    TimecodeFontOptions options)
    : _key(std::move(key))
    , _options(options)
{
    if (_options.frameRate <= 0.0) {
        _options.frameRate = 24.0;
    }
    _options.scale = std::max<uint32_t>(1, _options.scale);
}

uint64_t TimecodeProceduralSource::FrameIndexFor(double targetTime) const
{
    return FrameIndexForTime(targetTime, _options.frameRate);
}

MediaRange TimecodeProceduralSource::ValidRangeForFrame(uint64_t frame) const
{
    return ValidRangeForFrameTime(frame, _options.frameRate);
}

uint32_t TimecodeProceduralSource::ResolvedWidth() const
{
    return AutoTimecodeWidth(_options);
}

uint32_t TimecodeProceduralSource::ResolvedHeight() const
{
    return AutoTimecodeHeight(_options);
}

SourceCapabilities TimecodeProceduralSource::GetCapabilities() const
{
    SourceCapabilities caps;
    caps.kind = SourceKind::Procedural;
    caps.seekable = true;
    caps.deterministic = true;
    caps.realtime = false;
    caps.latestFrameOnly = false;
    caps.timeBase = TimeBase{ 1.0, "seconds" };
    caps.nominalFrameRate = _options.frameRate;
    caps.planes = PlaneMaskFromRole(PlaneRole::Color);

    PlaneDescriptor desc;
    desc.role = PlaneRole::Color;
    desc.format.layout = PlaneLayout::FourChannel;
    desc.format.dataType = PlaneDataType::UNorm8;
    desc.format.channelCount = 4;
    desc.format.bitDepth = 8;
    desc.format.colorSpace = ColorSpace::sRGB;
    desc.format.origin = TextureOrigin::TopLeft;
    desc.dimensions = GfVec2i(int(ResolvedWidth()), int(ResolvedHeight()));
    caps.planeDescriptors.push_back(desc);

    ProxyLevel native;
    native.level = 0;
    native.width = ResolvedWidth();
    native.height = ResolvedHeight();
    native.estimatedByteSize =
        size_t(ResolvedWidth()) * ResolvedHeight() * 4u;
    caps.proxyLadder.push_back(native);
    caps.supportedBackends = { GpuBackend::Hgi, GpuBackend::Metal, GpuBackend::OpenGL };
    caps.maxInFlightRequests = 2;
    caps.maxInFlightFrames = 2;
    return caps;
}

TimingHints TimecodeProceduralSource::GetTimingHints() const
{
    TimingHints hints;
    hints.latency.minSeconds = 0.0;
    hints.latency.typicalSeconds = 0.0;
    hints.latency.maxSeconds = 0.0;
    hints.preferredLookaheadSeconds = 0.05;
    hints.cache.recommendedCacheFrames = 2;
    hints.cache.recommendedCacheBytes =
        size_t(ResolvedWidth()) * ResolvedHeight() * 4u * 2u;
    return hints;
}

Readiness TimecodeProceduralSource::GetReadiness(
    double targetTime,
    const MediaRange &) const
{
    const double t = ClampTarget(targetTime);
    const uint64_t frame = FrameIndexForTime(t, _options.frameRate);
    std::lock_guard<std::mutex> lock(_mutex);
    uint64_t generation = _lastGeneration + 1;
    if (_hasLast && _lastFrame == frame) {
        generation = _lastGeneration > 0 ? _lastGeneration : 1;
    } else if (!_hasLast) {
        generation = 1;
    }
    return MakeReadyReadiness(t, ValidRangeForFrame(frame), generation);
}

void TimecodeProceduralSource::Prefetch(const AcquireRequest &) {}

Readiness TimecodeProceduralSource::TryAcquire(
    const AcquireRequest &request,
    FrameLease *outLease)
{
    const double t = ClampTarget(request.targetTime);
    const uint64_t frame = FrameIndexForTime(t, _options.frameRate);
    uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (!_hasLast || _lastFrame != frame) {
            ++_lastGeneration;
            _lastFrame = frame;
            _hasLast = true;
        }
        if (_lastGeneration == 0) {
            _lastGeneration = 1;
        }
        generation = _lastGeneration;
    }

    const uint32_t width = ResolvedWidth();
    const uint32_t height = ResolvedHeight();
    auto pixels = std::make_shared<std::vector<uint8_t>>(
        RenderTimecodeRgba(t, _options, nullptr, nullptr, nullptr, nullptr));
    const MediaRange range = ValidRangeForFrame(frame);
    if (outLease) {
        *outLease = MakeSinglePlaneLease(
            _key, t, range, generation, width, height, std::move(pixels));
    }
    return MakeReadyReadiness(t, range, generation);
}

SubscriptionId TimecodeProceduralSource::Subscribe(ReadinessCallback)
{
    return ++_nextSubscription;
}

void TimecodeProceduralSource::Unsubscribe(SubscriptionId) {}
void TimecodeProceduralSource::Flush(double) {}

// ===========================================================================
// PatternProceduralSource
// ===========================================================================

PatternProceduralSource::PatternProceduralSource(
    SourceKey key,
    ProceduralPatternOptions options)
    : _key(std::move(key))
    , _options(options)
{
    if (_options.frameRate <= 0.0) {
        _options.frameRate = 24.0;
    }
    _options.width = std::max<uint32_t>(1, _options.width);
    _options.height = std::max<uint32_t>(1, _options.height);
}

uint64_t PatternProceduralSource::FrameIndexFor(double targetTime) const
{
    return FrameIndexForTime(targetTime, _options.frameRate);
}

MediaRange PatternProceduralSource::ValidRangeForFrame(uint64_t frame) const
{
    return ValidRangeForFrameTime(frame, _options.frameRate);
}

std::vector<uint8_t> PatternProceduralSource::RenderFrame(uint64_t frame) const
{
    const uint32_t width = _options.width;
    const uint32_t height = _options.height;
    std::vector<uint8_t> pixels(size_t(width) * size_t(height) * 4u);
    const uint32_t phase = static_cast<uint32_t>(frame & 0xFFFFu);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t i = (size_t(y) * width + x) * 4u;
            if (_options.mode == ProceduralPatternMode::Checker) {
                const bool on = (((x / 8u) + (y / 8u) + phase) & 1u) != 0;
                const uint8_t base = on ? 220 : 35;
                pixels[i + 0] = base;
                pixels[i + 1] = uint8_t((base + phase * 13u) & 0xFFu);
                pixels[i + 2] = uint8_t((255u - base + phase * 7u) & 0xFFu);
                pixels[i + 3] = 255;
            } else {
                pixels[i + 0] = width > 1 ? uint8_t((x * 255u) / (width - 1)) : 0;
                pixels[i + 1] = height > 1 ? uint8_t((y * 255u) / (height - 1)) : 0;
                pixels[i + 2] = uint8_t((phase * 17u) & 0xFFu);
                pixels[i + 3] = 255;
            }
        }
    }
    return pixels;
}

SourceCapabilities PatternProceduralSource::GetCapabilities() const
{
    SourceCapabilities caps;
    caps.kind = SourceKind::Procedural;
    caps.seekable = true;
    caps.deterministic = true;
    caps.realtime = false;
    caps.latestFrameOnly = false;
    caps.timeBase = TimeBase{ 1.0, "seconds" };
    caps.nominalFrameRate = _options.frameRate;
    caps.planes = PlaneMaskFromRole(PlaneRole::Color);

    PlaneDescriptor desc;
    desc.role = PlaneRole::Color;
    desc.format.layout = PlaneLayout::FourChannel;
    desc.format.dataType = PlaneDataType::UNorm8;
    desc.format.channelCount = 4;
    desc.format.bitDepth = 8;
    desc.format.colorSpace = ColorSpace::sRGB;
    desc.format.origin = TextureOrigin::TopLeft;
    desc.dimensions = GfVec2i(int(_options.width), int(_options.height));
    caps.planeDescriptors.push_back(desc);
    caps.maxInFlightRequests = 2;
    caps.maxInFlightFrames = 2;
    caps.supportedBackends = { GpuBackend::Hgi, GpuBackend::Metal, GpuBackend::OpenGL };
    return caps;
}

TimingHints PatternProceduralSource::GetTimingHints() const
{
    TimingHints hints;
    hints.preferredLookaheadSeconds = 0.05;
    hints.cache.recommendedCacheFrames = 2;
    return hints;
}

Readiness PatternProceduralSource::GetReadiness(
    double targetTime,
    const MediaRange &) const
{
    const double t = ClampTarget(targetTime);
    const uint64_t frame = FrameIndexForTime(t, _options.frameRate);
    std::lock_guard<std::mutex> lock(_mutex);
    uint64_t generation = _lastGeneration + 1;
    if (_hasLast && _lastFrame == frame) {
        generation = _lastGeneration > 0 ? _lastGeneration : 1;
    } else if (!_hasLast) {
        generation = 1;
    }
    return MakeReadyReadiness(t, ValidRangeForFrame(frame), generation);
}

void PatternProceduralSource::Prefetch(const AcquireRequest &) {}

Readiness PatternProceduralSource::TryAcquire(
    const AcquireRequest &request,
    FrameLease *outLease)
{
    const double t = ClampTarget(request.targetTime);
    const uint64_t frame = FrameIndexForTime(t, _options.frameRate);
    uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (!_hasLast || _lastFrame != frame) {
            ++_lastGeneration;
            _lastFrame = frame;
            _hasLast = true;
        }
        if (_lastGeneration == 0) {
            _lastGeneration = 1;
        }
        generation = _lastGeneration;
    }
    auto pixels =
        std::make_shared<std::vector<uint8_t>>(RenderFrame(frame));
    const MediaRange range = ValidRangeForFrame(frame);
    if (outLease) {
        *outLease = MakeSinglePlaneLease(
            _key, t, range, generation, _options.width, _options.height,
            std::move(pixels));
    }
    return MakeReadyReadiness(t, range, generation);
}

SubscriptionId PatternProceduralSource::Subscribe(ReadinessCallback)
{
    return ++_nextSubscription;
}

void PatternProceduralSource::Unsubscribe(SubscriptionId) {}
void PatternProceduralSource::Flush(double) {}

// ===========================================================================
// ImageSequenceSource
// ===========================================================================

ImageSequenceSource::ImageSequenceSource(
    SourceKey key,
    ImageSequenceOptions options)
    : _key(std::move(key))
    , _options(options)
{
    if (_options.frameRate <= 0.0) {
        _options.frameRate = 24.0;
    }
    _options.frameCount = std::max<uint32_t>(1, _options.frameCount);
    _options.width = std::max<uint32_t>(1, _options.width);
    _options.height = std::max<uint32_t>(1, _options.height);
}

bool ImageSequenceSource::FrameForTarget(
    double targetTime, uint64_t *frameOut) const
{
    const double t = ClampTarget(targetTime);
    const double raw = std::floor(t * _options.frameRate + 1e-6);
    if (raw < 0.0 || raw >= double(_options.frameCount)) {
        return false;
    }
    if (frameOut) {
        *frameOut = static_cast<uint64_t>(raw);
    }
    return true;
}

MediaRange ImageSequenceSource::ValidRangeForFrame(uint64_t frame) const
{
    return ValidRangeForFrameTime(frame, _options.frameRate);
}

std::vector<uint8_t> ImageSequenceSource::RenderFrame(uint64_t frame) const
{
    const uint32_t width = _options.width;
    const uint32_t height = _options.height;
    std::vector<uint8_t> pixels(size_t(width) * size_t(height) * 4u);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t i = (size_t(y) * width + x) * 4u;
            const uint8_t r = uint8_t((frame * 37u + x * 3u) & 0xFFu);
            const uint8_t g = uint8_t((frame * 91u + y * 5u) & 0xFFu);
            const uint8_t b = uint8_t((frame * 17u + x + y) & 0xFFu);
            pixels[i + 0] = r;
            pixels[i + 1] = g;
            pixels[i + 2] = b;
            pixels[i + 3] = 255;
        }
    }
    return pixels;
}

SourceCapabilities ImageSequenceSource::GetCapabilities() const
{
    SourceCapabilities caps;
    caps.kind = SourceKind::ImageSequence;
    caps.seekable = true;
    caps.deterministic = true;
    caps.realtime = false;
    caps.latestFrameOnly = false;
    caps.timeBase = TimeBase{ 1.0, "seconds" };
    caps.nominalFrameRate = _options.frameRate;
    caps.planes = PlaneMaskFromRole(PlaneRole::Color);

    PlaneDescriptor desc;
    desc.role = PlaneRole::Color;
    desc.format.layout = PlaneLayout::FourChannel;
    desc.format.dataType = PlaneDataType::UNorm8;
    desc.format.channelCount = 4;
    desc.format.bitDepth = 8;
    desc.format.colorSpace = ColorSpace::sRGB;
    desc.format.origin = TextureOrigin::TopLeft;
    desc.dimensions = GfVec2i(int(_options.width), int(_options.height));
    caps.planeDescriptors.push_back(desc);
    caps.maxInFlightRequests = 2;
    caps.maxInFlightFrames = 2;
    caps.supportedBackends = { GpuBackend::Hgi, GpuBackend::Metal, GpuBackend::OpenGL };
    return caps;
}

TimingHints ImageSequenceSource::GetTimingHints() const
{
    TimingHints hints;
    hints.preferredLookaheadSeconds = 0.05;
    hints.cache.recommendedCacheFrames = 2;
    return hints;
}

Readiness ImageSequenceSource::GetReadiness(
    double targetTime,
    const MediaRange &) const
{
    uint64_t frame = 0;
    if (!FrameForTarget(targetTime, &frame)) {
        Readiness r;
        r.state = ReadinessState::Unavailable;
        r.reason = "target outside image sequence range";
        return r;
    }
    std::lock_guard<std::mutex> lock(_mutex);
    uint64_t generation = _lastGeneration + 1;
    if (_hasLast && _lastFrame == frame) {
        generation = _lastGeneration > 0 ? _lastGeneration : 1;
    } else if (!_hasLast) {
        generation = 1;
    }
    const double frameTime = double(frame) / _options.frameRate;
    return MakeReadyReadiness(
        frameTime, ValidRangeForFrame(frame), generation);
}

void ImageSequenceSource::Prefetch(const AcquireRequest &) {}

Readiness ImageSequenceSource::TryAcquire(
    const AcquireRequest &request,
    FrameLease *outLease)
{
    uint64_t frame = 0;
    if (!FrameForTarget(request.targetTime, &frame)) {
        Readiness r;
        r.state = ReadinessState::Unavailable;
        r.reason = "target outside image sequence range";
        return r;
    }
    uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (!_hasLast || _lastFrame != frame) {
            ++_lastGeneration;
            _lastFrame = frame;
            _hasLast = true;
        }
        if (_lastGeneration == 0) {
            _lastGeneration = 1;
        }
        generation = _lastGeneration;
    }
    auto pixels =
        std::make_shared<std::vector<uint8_t>>(RenderFrame(frame));
    const MediaRange range = ValidRangeForFrame(frame);
    const double frameTime = double(frame) / _options.frameRate;
    if (outLease) {
        *outLease = MakeSinglePlaneLease(
            _key, frameTime, range, generation, _options.width,
            _options.height, std::move(pixels));
    }
    return MakeReadyReadiness(frameTime, range, generation);
}

SubscriptionId ImageSequenceSource::Subscribe(ReadinessCallback)
{
    return ++_nextSubscription;
}

void ImageSequenceSource::Unsubscribe(SubscriptionId) {}
void ImageSequenceSource::Flush(double) {}

// ===========================================================================
// LiveCameraSource
// ===========================================================================

LiveCameraSource::LiveCameraSource(
    SourceKey key,
    LiveCameraOptions options)
    : _key(std::move(key))
    , _options(options)
{
    _options.width = std::max<uint32_t>(1, _options.width);
    _options.height = std::max<uint32_t>(1, _options.height);
    if (_options.nominalFrameRate <= 0.0) {
        _options.nominalFrameRate = 30.0;
    }
    if (_options.staleToleranceSeconds < 0.0) {
        _options.staleToleranceSeconds = 0.0;
    }
}

SourceCapabilities LiveCameraSource::GetCapabilities() const
{
    SourceCapabilities caps;
    caps.kind = SourceKind::LiveCamera;
    caps.seekable = false;
    caps.deterministic = false;
    caps.realtime = true;
    caps.latestFrameOnly = true;
    caps.timeBase = TimeBase{ 1.0, "seconds" };
    caps.nominalFrameRate = _options.nominalFrameRate;
    caps.staleToleranceSeconds = _options.staleToleranceSeconds;
    caps.planes = PlaneMaskFromRole(PlaneRole::Color);

    PlaneDescriptor desc;
    desc.role = PlaneRole::Color;
    desc.format.layout = PlaneLayout::FourChannel;
    desc.format.dataType = PlaneDataType::UNorm8;
    desc.format.channelCount = 4;
    desc.format.bitDepth = 8;
    desc.format.colorSpace = ColorSpace::sRGB;
    desc.format.origin = TextureOrigin::TopLeft;
    desc.dimensions = GfVec2i(int(_options.width), int(_options.height));
    caps.planeDescriptors.push_back(desc);
    caps.maxInFlightRequests = 1;
    caps.maxInFlightFrames = 1;
    caps.supportedBackends = { GpuBackend::Hgi, GpuBackend::Metal, GpuBackend::OpenGL };
    return caps;
}

TimingHints LiveCameraSource::GetTimingHints() const
{
    TimingHints hints;
    hints.latency.minSeconds = 0.0;
    hints.latency.typicalSeconds = 0.0;
    hints.latency.maxSeconds = 0.0;
    hints.preferredLookaheadSeconds = 0.0;
    hints.cache.recommendedCacheFrames = 1;
    return hints;
}

std::shared_ptr<std::vector<uint8_t>> LiveCameraSource::RenderFrame(
    uint32_t seed) const
{
    const uint32_t width = _options.width;
    const uint32_t height = _options.height;
    auto pixels = std::make_shared<std::vector<uint8_t>>(
        size_t(width) * size_t(height) * 4u);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t i = (size_t(y) * width + x) * 4u;
            const uint8_t r = uint8_t((seed * 29u + x * 5u) & 0xFFu);
            const uint8_t g = uint8_t((seed * 53u + y * 7u) & 0xFFu);
            const uint8_t b = uint8_t((seed * 11u + ((x / 8u) ^ (y / 8u))) & 0xFFu);
            (*pixels)[i + 0] = r;
            (*pixels)[i + 1] = g;
            (*pixels)[i + 2] = b;
            (*pixels)[i + 3] = 255;
        }
    }
    return pixels;
}

MediaRange LiveCameraSource::ComputeValidRange(
    const LatestFrame &frame) const
{
    MediaRange range;
    range.start = frame.captureTime;
    range.end = frame.captureTime +
        std::max(_options.staleToleranceSeconds, 1e-3);
    return range;
}

Readiness LiveCameraSource::ComputeReadiness(
    const LatestFrame &frame,
    double targetTime,
    const MediaRange &acceptableRange) const
{
    if (!frame.valid) {
        Readiness r;
        r.state = ReadinessState::Idle;
        r.reason = "live camera waiting for first frame";
        return r;
    }
    Readiness r;
    r.frameTime = frame.captureTime;
    r.validRange = ComputeValidRange(frame);
    r.generation = frame.generation;
    const bool withinRequest =
        acceptableRange.Contains(frame.captureTime, kEps);
    r.state = withinRequest ? ReadinessState::Ready
                            : ReadinessState::Stale;
    if (r.state == ReadinessState::Stale) {
        const double delta = targetTime - frame.captureTime;
        r.reason = "latest capture is " + std::to_string(delta) +
                   "s from requested target";
    }
    return r;
}

Readiness LiveCameraSource::GetReadiness(
    double targetTime,
    const MediaRange &acceptableRange) const
{
    std::lock_guard<std::mutex> lock(_mutex);
    return ComputeReadiness(_latest, targetTime, acceptableRange);
}

void LiveCameraSource::Prefetch(const AcquireRequest &) {}

Readiness LiveCameraSource::TryAcquire(
    const AcquireRequest &request,
    FrameLease *outLease)
{
    LatestFrame latest;
    Readiness readiness;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        latest = _latest;
        readiness = ComputeReadiness(latest, request.targetTime,
                                     request.acceptableRange);
    }
    if (!latest.valid || !latest.pixels) {
        return readiness;
    }
    if (readiness.state != ReadinessState::Ready &&
        readiness.state != ReadinessState::Stale) {
        return readiness;
    }
    if (outLease) {
        FrameLease lease;
        lease.sourceKey = _key;
        lease.frameTime = latest.captureTime;
        lease.validRange = ComputeValidRange(latest);
        lease.generation = latest.generation;
        lease.planes.push_back(MakeCpuRgbaPlane(
            _options.width, _options.height, latest.pixels,
            TextureOrigin::TopLeft));
        lease.releaseToken = MakeNoopToken();
        *outLease = std::move(lease);
    }
    return readiness;
}

SubscriptionId LiveCameraSource::Subscribe(ReadinessCallback callback)
{
    std::lock_guard<std::mutex> lock(_mutex);
    const SubscriptionId id = ++_nextSubscription;
    _callbacks.emplace_back(id, std::move(callback));
    return id;
}

void LiveCameraSource::Unsubscribe(SubscriptionId subscriptionId)
{
    std::lock_guard<std::mutex> lock(_mutex);
    auto it = std::remove_if(
        _callbacks.begin(), _callbacks.end(),
        [subscriptionId](const std::pair<SubscriptionId, ReadinessCallback> &p) {
            return p.first == subscriptionId;
        });
    _callbacks.erase(it, _callbacks.end());
}

void LiveCameraSource::Flush(double) {}

void LiveCameraSource::PushFrame(double captureTimeSeconds, uint32_t seed)
{
    Readiness callbackReadiness;
    std::vector<ReadinessCallback> callbacks;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _latest.valid = true;
        _latest.captureTime = captureTimeSeconds;
        _latest.generation = ++_nextGeneration;
        _latest.seed = seed;
        _latest.pixels = RenderFrame(seed);
        MediaRange exact;
        exact.start = captureTimeSeconds;
        exact.end = captureTimeSeconds;
        callbackReadiness =
            ComputeReadiness(_latest, captureTimeSeconds, exact);
        callbacks.reserve(_callbacks.size());
        for (const auto &entry : _callbacks) {
            callbacks.push_back(entry.second);
        }
    }
    for (const ReadinessCallback &callback : callbacks) {
        if (callback) {
            callback(callbackReadiness);
        }
    }
}

uint64_t LiveCameraSource::GetFrameGeneration() const
{
    std::lock_guard<std::mutex> lock(_mutex);
    return _latest.valid ? _latest.generation : 0;
}

// ===========================================================================
// Providers
// ===========================================================================

bool TimecodeProceduralProvider::CanResolve(
    const SourceOpenRequest &request) const
{
    const std::string provider = ToLower(request.key.provider);
    if (provider == SyntheticProviderNames::Timecode ||
        provider == "timecode") {
        return true;
    }
    if (provider == "proc" || provider == "procedural") {
        std::string mode;
        if (GetStringParam(request, "mode", &mode) &&
            ToLower(mode) == "timecode") {
            return true;
        }
        if (ContainsCI(request.key.resource, "timecode") ||
            ContainsCI(request.location, "timecode")) {
            return true;
        }
    }
    return false;
}

std::shared_ptr<DynamicTextureSource> TimecodeProceduralProvider::OpenSource(
    const SourceOpenRequest &request,
    Diagnostic *diagnostic)
{
    TimecodeFontOptions options;
    double frameRate = options.frameRate;
    if (GetDoubleParam(request, "frameRate", &frameRate) ||
        GetDoubleParam(request, "fps", &frameRate)) {
        options.frameRate = frameRate;
    }
    uint32_t value = 0;
    if (GetUIntParam(request, "scale", &value)) {
        options.scale = std::max<uint32_t>(1, value);
    }
    if (GetUIntParam(request, "padding", &value)) {
        options.padding = value;
    }
    if (GetUIntParam(request, "width", &value)) {
        options.width = value;
    }
    if (GetUIntParam(request, "height", &value)) {
        options.height = value;
    }
    if (!(options.frameRate > 0.0) || options.scale == 0 ||
        options.width > 16384 || options.height > 16384) {
        SetFailureDiagnostic(diagnostic, "invalid timecode provider parameters");
        return nullptr;
    }
    return std::make_shared<TimecodeProceduralSource>(
        request.key, options);
}

bool PatternProceduralProvider::CanResolve(
    const SourceOpenRequest &request) const
{
    const std::string provider = ToLower(request.key.provider);
    if (provider == SyntheticProviderNames::Pattern || provider == "pattern") {
        return true;
    }
    if (provider == "proc" || provider == "procedural") {
        std::string mode;
        if (GetStringParam(request, "mode", &mode) &&
            ToLower(mode) == "timecode") {
            return false;
        }
        return !ContainsCI(request.key.resource, "timecode") &&
               !ContainsCI(request.location, "timecode");
    }
    return false;
}

std::shared_ptr<DynamicTextureSource> PatternProceduralProvider::OpenSource(
    const SourceOpenRequest &request,
    Diagnostic *diagnostic)
{
    ProceduralPatternOptions options;
    double frameRate = options.frameRate;
    if (GetDoubleParam(request, "frameRate", &frameRate) ||
        GetDoubleParam(request, "fps", &frameRate)) {
        options.frameRate = frameRate;
    }
    uint32_t value = 0;
    if (GetUIntParam(request, "width", &value)) {
        options.width = value;
    }
    if (GetUIntParam(request, "height", &value)) {
        options.height = value;
    }
    std::string mode;
    if (GetStringParam(request, "mode", &mode)) {
        const std::string modeLower = ToLower(mode);
        if (modeLower == "checker") {
            options.mode = ProceduralPatternMode::Checker;
        } else if (modeLower == "gradient") {
            options.mode = ProceduralPatternMode::Gradient;
        } else {
            SetFailureDiagnostic(
                diagnostic, "unknown procedural pattern mode '" + mode + "'");
            return nullptr;
        }
    }
    if (!(options.frameRate > 0.0) || options.width == 0 ||
        options.height == 0 || options.width > 16384 ||
        options.height > 16384) {
        SetFailureDiagnostic(diagnostic, "invalid pattern provider parameters");
        return nullptr;
    }
    return std::make_shared<PatternProceduralSource>(request.key, options);
}

bool ImageSequenceProvider::CanResolve(
    const SourceOpenRequest &request) const
{
    const std::string provider = ToLower(request.key.provider);
    return provider == SyntheticProviderNames::ImageSequence ||
           provider == "imagesequence" || provider == "image_sequence" ||
           provider == "seq";
}

std::shared_ptr<DynamicTextureSource> ImageSequenceProvider::OpenSource(
    const SourceOpenRequest &request,
    Diagnostic *diagnostic)
{
    ImageSequenceOptions options;
    double frameRate = options.frameRate;
    if (GetDoubleParam(request, "frameRate", &frameRate) ||
        GetDoubleParam(request, "fps", &frameRate)) {
        options.frameRate = frameRate;
    }
    uint32_t value = 0;
    if (GetUIntParam(request, "frameCount", &value) ||
        GetUIntParam(request, "frames", &value)) {
        options.frameCount = value;
    }
    if (GetUIntParam(request, "width", &value)) {
        options.width = value;
    }
    if (GetUIntParam(request, "height", &value)) {
        options.height = value;
    }
    if (!(options.frameRate > 0.0) || options.frameCount == 0 ||
        options.width == 0 || options.height == 0 ||
        options.width > 16384 || options.height > 16384) {
        SetFailureDiagnostic(
            diagnostic, "invalid image sequence provider parameters");
        return nullptr;
    }
    return std::make_shared<ImageSequenceSource>(request.key, options);
}

bool LiveCameraProvider::CanResolve(
    const SourceOpenRequest &request) const
{
    const std::string provider = ToLower(request.key.provider);
    return provider == SyntheticProviderNames::LiveCamera ||
           provider == "live" || provider == "camera";
}

std::shared_ptr<DynamicTextureSource> LiveCameraProvider::OpenSource(
    const SourceOpenRequest &request,
    Diagnostic *diagnostic)
{
    LiveCameraOptions options;
    double frameRate = options.nominalFrameRate;
    if (GetDoubleParam(request, "frameRate", &frameRate) ||
        GetDoubleParam(request, "fps", &frameRate)) {
        options.nominalFrameRate = frameRate;
    }
    double staleTolerance = options.staleToleranceSeconds;
    if (GetDoubleParam(request, "staleToleranceSeconds", &staleTolerance)) {
        options.staleToleranceSeconds = staleTolerance;
    }
    uint32_t value = 0;
    if (GetUIntParam(request, "width", &value)) {
        options.width = value;
    }
    if (GetUIntParam(request, "height", &value)) {
        options.height = value;
    }
    if (!(options.nominalFrameRate > 0.0) || options.width == 0 ||
        options.height == 0 || options.staleToleranceSeconds < 0.0 ||
        options.width > 16384 || options.height > 16384) {
        SetFailureDiagnostic(
            diagnostic, "invalid live camera provider parameters");
        return nullptr;
    }
    return std::make_shared<LiveCameraSource>(request.key, options);
}

// ===========================================================================
// MultiPlaneProceduralSource (Color + Alpha + Depth)
// ===========================================================================

MultiPlaneProceduralSource::MultiPlaneProceduralSource(
    SourceKey key,
    MultiPlaneProceduralOptions options)
    : _key(std::move(key))
    , _options(options)
{
    if (_options.frameRate <= 0.0) {
        _options.frameRate = 24.0;
    }
    _options.width = std::max<uint32_t>(1, _options.width);
    _options.height = std::max<uint32_t>(1, _options.height);
}

uint64_t MultiPlaneProceduralSource::FrameIndexFor(double targetTime) const
{
    return FrameIndexForTime(targetTime, _options.frameRate);
}

MediaRange MultiPlaneProceduralSource::ValidRangeForFrame(uint64_t frame) const
{
    return ValidRangeForFrameTime(frame, _options.frameRate);
}

SourceCapabilities MultiPlaneProceduralSource::GetCapabilities() const
{
    SourceCapabilities caps;
    caps.kind = SourceKind::Procedural;
    caps.seekable = true;
    caps.deterministic = true;
    caps.realtime = false;
    caps.latestFrameOnly = false;
    caps.timeBase = TimeBase{ 1.0, "seconds" };
    caps.nominalFrameRate = _options.frameRate;
    caps.planes = PlaneMaskFromRole(PlaneRole::Color) |
                  PlaneMaskFromRole(PlaneRole::Alpha) |
                  PlaneMaskFromRole(PlaneRole::Depth);

    PlaneDescriptor color;
    color.role = PlaneRole::Color;
    color.format.layout = PlaneLayout::FourChannel;
    color.format.dataType = PlaneDataType::UNorm8;
    color.format.channelCount = 4;
    color.format.bitDepth = 8;
    color.format.colorSpace = ColorSpace::sRGB;
    color.format.origin = TextureOrigin::TopLeft;
    color.dimensions = GfVec2i(int(_options.width), int(_options.height));
    caps.planeDescriptors.push_back(color);

    PlaneDescriptor alpha;
    alpha.role = PlaneRole::Alpha;
    alpha.format.layout = PlaneLayout::SingleChannel;
    alpha.format.dataType = PlaneDataType::UNorm8;
    alpha.format.channelCount = 1;
    alpha.format.bitDepth = 8;
    alpha.format.colorSpace = ColorSpace::Linear;
    alpha.format.alphaMode = AlphaMode::Straight;
    alpha.format.origin = TextureOrigin::TopLeft;
    alpha.dimensions = color.dimensions;
    caps.planeDescriptors.push_back(alpha);

    PlaneDescriptor depth;
    depth.role = PlaneRole::Depth;
    depth.format.layout = PlaneLayout::SingleChannel;
    depth.format.dataType = PlaneDataType::UNorm8;
    depth.format.channelCount = 1;
    depth.format.bitDepth = 8;
    depth.format.colorSpace = ColorSpace::Linear;
    depth.format.origin = TextureOrigin::TopLeft;
    depth.dimensions = color.dimensions;
    caps.planeDescriptors.push_back(depth);

    caps.maxInFlightRequests = 2;
    caps.maxInFlightFrames = 2;
    caps.supportedBackends = { GpuBackend::Hgi, GpuBackend::Metal, GpuBackend::OpenGL };
    return caps;
}

TimingHints MultiPlaneProceduralSource::GetTimingHints() const
{
    TimingHints hints;
    hints.preferredLookaheadSeconds = 0.05;
    hints.cache.recommendedCacheFrames = 2;
    return hints;
}

Readiness MultiPlaneProceduralSource::GetReadiness(
    double targetTime,
    const MediaRange &) const
{
    const double t = ClampTarget(targetTime);
    const uint64_t frame = FrameIndexForTime(t, _options.frameRate);
    std::lock_guard<std::mutex> lock(_mutex);
    uint64_t generation = _lastGeneration + 1;
    if (_hasLast && _lastFrame == frame) {
        generation = _lastGeneration > 0 ? _lastGeneration : 1;
    } else if (!_hasLast) {
        generation = 1;
    }
    return MakeReadyReadiness(t, ValidRangeForFrame(frame), generation);
}

void MultiPlaneProceduralSource::Prefetch(const AcquireRequest &) {}

Readiness MultiPlaneProceduralSource::TryAcquire(
    const AcquireRequest &request,
    FrameLease *outLease)
{
    const double t = ClampTarget(request.targetTime);
    const uint64_t frame = FrameIndexForTime(t, _options.frameRate);
    uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (!_hasLast || _lastFrame != frame) {
            ++_lastGeneration;
            _lastFrame = frame;
            _hasLast = true;
        }
        if (_lastGeneration == 0) {
            _lastGeneration = 1;
        }
        generation = _lastGeneration;
    }

    const uint32_t width = _options.width;
    const uint32_t height = _options.height;
    auto colorPixels = std::make_shared<std::vector<uint8_t>>(
        size_t(width) * height * 4u);
    auto alphaPixels = std::make_shared<std::vector<uint8_t>>(
        size_t(width) * height);
    auto depthPixels = std::make_shared<std::vector<uint8_t>>(
        size_t(width) * height);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t ci = (size_t(y) * width + x) * 4u;
            (*colorPixels)[ci + 0] = uint8_t((x * 255u) / std::max(1u, width - 1));
            (*colorPixels)[ci + 1] = uint8_t((y * 255u) / std::max(1u, height - 1));
            (*colorPixels)[ci + 2] = uint8_t((frame * 31u) & 0xFFu);
            (*colorPixels)[ci + 3] = 255;
            const size_t si = size_t(y) * width + x;
            (*alphaPixels)[si] = uint8_t((x + y + frame) & 0xFFu);
            (*depthPixels)[si] = uint8_t(((x * 7u + y * 3u + frame * 11u)) & 0xFFu);
        }
    }

    const MediaRange range = ValidRangeForFrame(frame);
    if (outLease) {
        FrameLease lease;
        lease.sourceKey = _key;
        lease.frameTime = t;
        lease.validRange = range;
        lease.generation = generation;
        lease.planes.push_back(MakeCpuRgbaPlane(
            width, height, std::move(colorPixels), TextureOrigin::TopLeft));
        lease.planes.push_back(MakeCpuSingleChannelPlane(
            PlaneRole::Alpha, width, height, std::move(alphaPixels),
            ColorSpace::Linear, AlphaMode::Straight));
        lease.planes.push_back(MakeCpuSingleChannelPlane(
            PlaneRole::Depth, width, height, std::move(depthPixels),
            ColorSpace::Linear, AlphaMode::None));
        lease.releaseToken = MakeNoopToken();
        *outLease = std::move(lease);
    }
    return MakeReadyReadiness(t, range, generation);
}

SubscriptionId MultiPlaneProceduralSource::Subscribe(ReadinessCallback)
{
    return ++_nextSubscription;
}

void MultiPlaneProceduralSource::Unsubscribe(SubscriptionId) {}
void MultiPlaneProceduralSource::Flush(double) {}

bool MultiPlaneProceduralProvider::CanResolve(
    const SourceOpenRequest &request) const
{
    const std::string provider = ToLower(request.key.provider);
    return provider == SyntheticProviderNames::MultiPlane ||
           provider == "multipane" || provider == "multiplane";
}

std::shared_ptr<DynamicTextureSource> MultiPlaneProceduralProvider::OpenSource(
    const SourceOpenRequest &request,
    Diagnostic *diagnostic)
{
    MultiPlaneProceduralOptions options;
    double frameRate = options.frameRate;
    if (GetDoubleParam(request, "frameRate", &frameRate) ||
        GetDoubleParam(request, "fps", &frameRate)) {
        options.frameRate = frameRate;
    }
    uint32_t value = 0;
    if (GetUIntParam(request, "width", &value)) {
        options.width = value;
    }
    if (GetUIntParam(request, "height", &value)) {
        options.height = value;
    }
    if (!(options.frameRate > 0.0) || options.width == 0 ||
        options.height == 0 || options.width > 16384 ||
        options.height > 16384) {
        SetFailureDiagnostic(
            diagnostic, "invalid multi-plane provider parameters");
        return nullptr;
    }
    return std::make_shared<MultiPlaneProceduralSource>(
        request.key, options);
}

// ===========================================================================
// AsyncProceduralSource (fake GPU payload + native fence)
// ===========================================================================

AsyncProceduralSource::AsyncProceduralSource(
    SourceKey key,
    AsyncProceduralOptions options)
    : _key(std::move(key))
    , _options(options)
{
    if (_options.frameRate <= 0.0) {
        _options.frameRate = 24.0;
    }
    _options.width = std::max<uint32_t>(1, _options.width);
    _options.height = std::max<uint32_t>(1, _options.height);
}

SourceCapabilities AsyncProceduralSource::GetCapabilities() const
{
    SourceCapabilities caps;
    caps.kind = SourceKind::Procedural;
    caps.seekable = false;
    caps.deterministic = true;
    caps.realtime = false;
    caps.latestFrameOnly = false;
    caps.timeBase = TimeBase{ 1.0, "seconds" };
    caps.nominalFrameRate = _options.frameRate;
    caps.planes = PlaneMaskFromRole(PlaneRole::Color);

    PlaneDescriptor desc;
    desc.role = PlaneRole::Color;
    desc.format.layout = PlaneLayout::FourChannel;
    desc.format.dataType = PlaneDataType::UNorm8;
    desc.format.channelCount = 4;
    desc.format.bitDepth = 8;
    desc.format.colorSpace = ColorSpace::sRGB;
    desc.dimensions = GfVec2i(int(_options.width), int(_options.height));
    caps.planeDescriptors.push_back(desc);
    caps.maxInFlightRequests = 2;
    caps.maxInFlightFrames = 2;
    caps.supportedBackends = { GpuBackend::Hgi };
    return caps;
}

TimingHints AsyncProceduralSource::GetTimingHints() const
{
    TimingHints hints;
    hints.latency.minSeconds = 0.005;
    hints.latency.typicalSeconds = 0.010;
    hints.latency.maxSeconds = 0.020;
    hints.preroll.frames = 1;
    hints.preferredLookaheadSeconds = 0.10;
    return hints;
}

MediaRange AsyncProceduralSource::ValidRangeFor(double frameTime) const
{
    MediaRange range;
    range.start = frameTime;
    range.end = frameTime + (1.0 / std::max(1.0, _options.frameRate));
    return range;
}

Readiness AsyncProceduralSource::ComputeReadiness(
    double targetTime,
    const MediaRange &acceptableRange) const
{
    Readiness r;
    if (_failed) {
        r.state = ReadinessState::Failed;
        r.reason = _failureReason;
        return r;
    }
    if (_pending) {
        r.state = ReadinessState::Pending;
        r.estimatedReadyInSeconds =
            std::max(0.0, _pendingTarget - targetTime);
        r.reason = "synthetic async frame pending completion";
        return r;
    }
    if (_ready && acceptableRange.Contains(_readyTarget, kEps) &&
        ValidRangeFor(_readyTarget).Contains(targetTime, 1e-9)) {
        r.state = ReadinessState::Ready;
        r.frameTime = _readyTarget;
        r.validRange = ValidRangeFor(_readyTarget);
        r.generation = _generation;
        return r;
    }
    r.state = ReadinessState::Idle;
    r.reason = "no completed async frame for target";
    return r;
}

Readiness AsyncProceduralSource::GetReadiness(
    double targetTime,
    const MediaRange &acceptableRange) const
{
    std::lock_guard<std::mutex> lock(_mutex);
    return ComputeReadiness(targetTime, acceptableRange);
}

void AsyncProceduralSource::Prefetch(const AcquireRequest &request)
{
    std::lock_guard<std::mutex> lock(_mutex);
    if (_failed) {
        return;
    }
    ++_prefetchCount;
    if (!_ready || std::fabs(_readyTarget - request.targetTime) > kEps) {
        _pending = true;
        _pendingTarget = request.targetTime;
    }
}

Readiness AsyncProceduralSource::TryAcquire(
    const AcquireRequest &request,
    FrameLease *outLease)
{
    std::lock_guard<std::mutex> lock(_mutex);
    Readiness r = ComputeReadiness(request.targetTime,
                                   request.acceptableRange);
    if (r.state != ReadinessState::Ready) {
        return r;
    }
    if (outLease) {
        FrameLease lease;
        lease.sourceKey = _key;
        lease.frameTime = _readyTarget;
        lease.validRange = ValidRangeFor(_readyTarget);
        lease.generation = _generation;
        lease.planes.push_back(MakeSyntheticGpuPlane(
            _options.width, _options.height, _generation));
        lease.releaseToken = MakeNoopToken();
        *outLease = std::move(lease);
    }
    return r;
}

SubscriptionId AsyncProceduralSource::Subscribe(ReadinessCallback callback)
{
    std::lock_guard<std::mutex> lock(_mutex);
    const SubscriptionId id = ++_nextSubscription;
    _callbacks.emplace_back(id, std::move(callback));
    return id;
}

void AsyncProceduralSource::Unsubscribe(SubscriptionId subscriptionId)
{
    std::lock_guard<std::mutex> lock(_mutex);
    auto it = std::remove_if(
        _callbacks.begin(), _callbacks.end(),
        [subscriptionId](const std::pair<SubscriptionId, ReadinessCallback> &p) {
            return p.first == subscriptionId;
        });
    _callbacks.erase(it, _callbacks.end());
}

void AsyncProceduralSource::Flush(double newestTargetHint)
{
    std::lock_guard<std::mutex> lock(_mutex);
    if (_pending && std::fabs(_pendingTarget - newestTargetHint) > kEps) {
        _pending = false;
    }
}

void AsyncProceduralSource::CompletePendingFrame()
{
    Readiness readiness;
    std::vector<ReadinessCallback> callbacks;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (_failed || !_pending) {
            return;
        }
        _pending = false;
        _ready = true;
        _readyTarget = _pendingTarget;
        ++_generation;
        MediaRange exact;
        exact.start = _readyTarget;
        exact.end = _readyTarget;
        readiness = ComputeReadiness(_readyTarget, exact);
        for (const auto &entry : _callbacks) {
            callbacks.push_back(entry.second);
        }
    }
    for (const ReadinessCallback &cb : callbacks) {
        if (cb) {
            cb(readiness);
        }
    }
}

void AsyncProceduralSource::Fail(const std::string &reason)
{
    Readiness readiness;
    std::vector<ReadinessCallback> callbacks;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _failed = true;
        _pending = false;
        _ready = false;
        _failureReason = reason;
        readiness.state = ReadinessState::Failed;
        readiness.reason = reason;
        for (const auto &entry : _callbacks) {
            callbacks.push_back(entry.second);
        }
    }
    for (const ReadinessCallback &cb : callbacks) {
        if (cb) {
            cb(readiness);
        }
    }
}

void AsyncProceduralSource::Reset()
{
    std::lock_guard<std::mutex> lock(_mutex);
    _pending = false;
    _ready = false;
    _failed = false;
    _failureReason.clear();
}

bool AsyncProceduralSource::IsPending() const
{
    std::lock_guard<std::mutex> lock(_mutex);
    return _pending;
}

bool AsyncProceduralSource::IsFailed() const
{
    std::lock_guard<std::mutex> lock(_mutex);
    return _failed;
}

bool AsyncProceduralSource::HasReadyFrame() const
{
    std::lock_guard<std::mutex> lock(_mutex);
    return _ready;
}

uint64_t AsyncProceduralSource::GetGeneration() const
{
    std::lock_guard<std::mutex> lock(_mutex);
    return _generation;
}

int AsyncProceduralSource::PrefetchCount() const
{
    std::lock_guard<std::mutex> lock(_mutex);
    return _prefetchCount;
}

bool AsyncProceduralProvider::CanResolve(
    const SourceOpenRequest &request) const
{
    const std::string provider = ToLower(request.key.provider);
    return provider == SyntheticProviderNames::Async ||
           provider == "async" || provider == "async-procedural";
}

std::shared_ptr<DynamicTextureSource> AsyncProceduralProvider::OpenSource(
    const SourceOpenRequest &request,
    Diagnostic *diagnostic)
{
    AsyncProceduralOptions options;
    double frameRate = options.frameRate;
    if (GetDoubleParam(request, "frameRate", &frameRate) ||
        GetDoubleParam(request, "fps", &frameRate)) {
        options.frameRate = frameRate;
    }
    uint32_t value = 0;
    if (GetUIntParam(request, "width", &value)) {
        options.width = value;
    }
    if (GetUIntParam(request, "height", &value)) {
        options.height = value;
    }
    if (!(options.frameRate > 0.0) || options.width == 0 ||
        options.height == 0 || options.width > 16384 ||
        options.height > 16384) {
        SetFailureDiagnostic(
            diagnostic, "invalid async provider parameters");
        return nullptr;
    }
    return std::make_shared<AsyncProceduralSource>(request.key, options);
}

void RegisterSyntheticProviders(DynamicTextureRegistry &registry)
{
    registry.RegisterProvider(std::make_shared<TimecodeProceduralProvider>());
    registry.RegisterProvider(std::make_shared<PatternProceduralProvider>());
    registry.RegisterProvider(std::make_shared<MultiPlaneProceduralProvider>());
    registry.RegisterProvider(std::make_shared<AsyncProceduralProvider>());
    registry.RegisterProvider(std::make_shared<ImageSequenceProvider>());
    registry.RegisterProvider(std::make_shared<LiveCameraProvider>());
}

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE
