//
// Copyright 2026
//
// Value types for the idealized dynamic/streaming texture contract.
// This header is renderer-agnostic: it depends only on pxr base/gf types and
// standard C++17, not on hdSt or Hgi.
#ifndef USD_DYNAMIC_TEXTURES_DYNAMIC_TEXTURE_TYPES_H
#define USD_DYNAMIC_TEXTURES_DYNAMIC_TEXTURE_TYPES_H

#include "pxr/pxr.h"
#include "pxr/base/gf/vec2i.h"
#include "pxr/base/tf/token.h"
#include "pxr/base/vt/value.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

// ===========================================================================
// Time, source keys, planes
// ===========================================================================

/// Identifies one dynamic texture source *use*. provider+resource identifies
/// the content; useId distinguishes multiple scene uses of the same content
/// (e.g. the same video file retimed differently on two materials).
struct SourceKey
{
    std::string provider;  // e.g. "video", "imageSequence", "procedural", "liveCamera"
    std::string resource;  // provider-specific resource/path/URI
    std::string useId;     // optional per-use/scene identity; empty = default use

    bool operator==(const SourceKey &rhs) const
    {
        return provider == rhs.provider &&
               resource == rhs.resource &&
               useId == rhs.useId;
    }
    bool operator!=(const SourceKey &rhs) const { return !(*this == rhs); }
    bool operator<(const SourceKey &rhs) const
    {
        return std::tie(provider, resource, useId) <
               std::tie(rhs.provider, rhs.resource, rhs.useId);
    }
    bool IsEmpty() const { return provider.empty() && resource.empty(); }

    std::string ToString() const
    {
        std::string result = provider + ":" + resource;
        if (!useId.empty()) {
            result += "#" + useId;
        }
        return result;
    }
};

struct TimeBase
{
    /// Ticks per second. MediaTime values in the contract are in ticks of the
    /// source's declared timebase; default 1 tick == 1 second.
    double ticksPerSecond = 1.0;
    std::string name = "seconds";

    bool IsValid() const
    {
        return std::isfinite(ticksPerSecond) && ticksPerSecond > 0.0;
    }
    double ToSeconds(double ticks) const
    {
        return IsValid() ? ticks / ticksPerSecond : 0.0;
    }
    double FromSeconds(double seconds) const
    {
        return IsValid() ? seconds * ticksPerSecond : 0.0;
    }
};

/// Optional-bounded range in source media timebase ticks. Empty bounds mean
/// unbounded on that side.
struct MediaRange
{
    std::optional<double> start;
    std::optional<double> end;

    bool IsEmpty() const
    {
        return start && end && *end < *start;
    }

    bool Contains(double t, double tolerance = 0.0) const
    {
        if (IsEmpty()) {
            return false;
        }
        if (start && t < *start - tolerance) {
            return false;
        }
        if (end && t > *end + tolerance) {
            return false;
        }
        return true;
    }

    bool Overlaps(const MediaRange &rhs) const
    {
        if (IsEmpty() || rhs.IsEmpty()) {
            return false;
        }
        if (end && rhs.start && *end < *rhs.start) {
            return false;
        }
        if (rhs.end && start && *rhs.end < *start) {
            return false;
        }
        return true;
    }
};

enum class SourceKind
{
    Unknown = 0,
    FileVideo,
    ImageSequence,
    Procedural,
    LiveCamera,
    Composite
};

enum class PlaneRole : uint32_t
{
    Color = 0,
    Alpha = 1,
    Depth = 2,
    Other = 3
};

using PlaneMask = uint32_t;

inline constexpr PlaneMask PlaneMaskFromRole(PlaneRole role)
{
    return PlaneMask(1u) << static_cast<uint32_t>(role);
}

inline constexpr PlaneMask operator|(PlaneRole lhs, PlaneRole rhs)
{
    return PlaneMaskFromRole(lhs) | PlaneMaskFromRole(rhs);
}

inline constexpr PlaneMask operator|(PlaneMask lhs, PlaneRole rhs)
{
    return lhs | PlaneMaskFromRole(rhs);
}

inline constexpr bool HasPlane(PlaneMask mask, PlaneRole role)
{
    return (mask & PlaneMaskFromRole(role)) != 0;
}

inline constexpr PlaneMask AllPlaneMask =
    PlaneMaskFromRole(PlaneRole::Color) |
    PlaneMaskFromRole(PlaneRole::Alpha) |
    PlaneMaskFromRole(PlaneRole::Depth) |
    PlaneMaskFromRole(PlaneRole::Other);

enum class GpuBackend
{
    Unknown = 0,
    Metal,
    Vulkan,
    OpenGL,
    D3D12,
    Hgi
};

enum class PlaneLayout
{
    Unknown = 0,
    SingleChannel,  // R / Y / depth
    TwoChannel,     // RG / CbCr / depth+alpha
    ThreeChannel,   // RGB
    FourChannel,    // RGBA
    YCbCrY,
    YCbCrCbCr
};

enum class PlaneDataType
{
    Unknown = 0,
    UNorm8,
    SNorm8,
    UNorm16,
    UInt16,
    Float16,
    Float32,
    UInt32
};

enum class ColorSpace
{
    Unknown = 0,
    Linear,
    sRGB,
    DisplayP3,
    Rec709,
    Rec2020
};

enum class YCbCrMatrix
{
    None = 0,
    BT601,
    BT709,
    BT2020
};

enum class YCbCrRange
{
    Unknown = 0,
    Full,
    Limited
};

enum class AlphaMode
{
    None = 0,
    Straight,
    Premultiplied
};

enum class TextureOrigin
{
    BottomLeft = 0,  // USD/Storm convention
    TopLeft
};

struct PlaneFormat
{
    PlaneLayout layout = PlaneLayout::Unknown;
    PlaneDataType dataType = PlaneDataType::Unknown;
    uint32_t channelCount = 0;
    uint32_t bitDepth = 0;
    ColorSpace colorSpace = ColorSpace::Unknown;
    YCbCrMatrix ycbcrMatrix = YCbCrMatrix::None;
    YCbCrRange ycbcrRange = YCbCrRange::Unknown;
    AlphaMode alphaMode = AlphaMode::None;
    TextureOrigin origin = TextureOrigin::BottomLeft;
    /// Optional provider-specific encoding/format token (e.g. "NV12",
    /// "ProRes4444", "P010"); empty when standard fields suffice.
    TfToken encodingName;

    bool IsValid() const
    {
        return layout != PlaneLayout::Unknown &&
               dataType != PlaneDataType::Unknown &&
               channelCount > 0 && bitDepth > 0;
    }
};

struct PlaneDescriptor
{
    PlaneRole role = PlaneRole::Color;
    PlaneFormat format;
    GfVec2i dimensions = GfVec2i(0, 0);
    /// Number of planes/groups the payload supplies for this role (e.g. 2 for
    /// separate Y + CbCr hardware planes).
    uint32_t planeCount = 1;

    bool IsValid() const
    {
        return format.IsValid() && dimensions[0] > 0 && dimensions[1] > 0 &&
               planeCount > 0;
    }
};

struct ProxyLevel
{
    uint32_t level = 0;  // 0 = native/highest
    uint32_t width = 0;
    uint32_t height = 0;
    std::optional<size_t> estimatedByteSize;
};

// ===========================================================================
// Hints (advisory only; Readiness is truth)
// ===========================================================================

struct LatencyHint
{
    double minSeconds = 0.0;
    double typicalSeconds = 0.0;
    double maxSeconds = 0.0;

    bool IsValid() const
    {
        return std::isfinite(minSeconds) && std::isfinite(typicalSeconds) &&
               std::isfinite(maxSeconds) && minSeconds >= 0.0 &&
               typicalSeconds >= minSeconds && maxSeconds >= typicalSeconds;
    }

    /// Conservative request lead hint for scheduling.
    double SafeLeadSeconds() const
    {
        return std::max(maxSeconds, typicalSeconds);
    }
};

struct PrerollHint
{
    double seconds = 0.0;
    uint32_t frames = 0;
    /// Optional GOP/keyframe interval for seek-cost estimation.
    double keyframeIntervalSeconds = 0.0;
};

struct CacheHint
{
    std::optional<size_t> maxBytesInFlight;
    std::optional<size_t> recommendedCacheBytes;
    std::optional<uint32_t> recommendedCacheFrames;
};

struct TimingHints
{
    LatencyHint latency;
    double seekLatencySeconds = 0.0;
    PrerollHint preroll;
    double preferredLookaheadSeconds = 0.0;
    CacheHint cache;
    std::optional<uint32_t> preferredProxyLevel;
    /// Optional view hint supplied by a consumer/scheduler for proxy choice.
    std::optional<size_t> preferredProxyByteBudget;

    /// Lead time the scheduler should use before a render target.
    double GetRequestLeadSeconds() const
    {
        return std::max(latency.SafeLeadSeconds(), preroll.seconds);
    }

    double GetPrerollLeadSeconds(double nominalFrameRate = 0.0) const
    {
        double frameSeconds = 0.0;
        if (preroll.frames > 0 && nominalFrameRate > 0.0) {
            frameSeconds = double(preroll.frames) / nominalFrameRate;
        }
        return std::max(preroll.seconds, frameSeconds);
    }
};

// ===========================================================================
// Capabilities, readiness, requests, diagnostics
// ===========================================================================

struct SourceCapabilities
{
    SourceKind kind = SourceKind::Unknown;
    bool seekable = false;
    bool deterministic = false;
    bool realtime = false;
    bool latestFrameOnly = false;
    TimeBase timeBase;
    double nominalFrameRate = 0.0;
    double staleToleranceSeconds = 0.0;
    PlaneMask planes = 0;
    std::vector<PlaneDescriptor> planeDescriptors;
    std::vector<GpuBackend> supportedBackends;
    std::vector<ProxyLevel> proxyLadder;
    uint32_t maxInFlightRequests = 0;
    uint32_t maxInFlightFrames = 0;

    bool HasPlane(PlaneRole role) const
    {
        return UsdDynamicTextures::HasPlane(planes, role);
    }
};

enum class ReadinessState
{
    Unavailable = 0,
    Idle,
    Prerolling,
    Pending,
    Ready,
    Stale,
    Failed
};

struct Readiness
{
    ReadinessState state = ReadinessState::Unavailable;
    std::optional<double> frameTime;
    std::optional<MediaRange> validRange;
    uint64_t generation = 0;
    std::optional<double> estimatedReadyInSeconds;
    std::string reason;
    bool hasUsableFallback = false;
    bool hasPreviousFrame = false;

    bool IsReady() const { return state == ReadinessState::Ready; }
    bool IsFailure() const { return state == ReadinessState::Failed; }
    bool HasUsableFrame() const
    {
        return (state == ReadinessState::Ready ||
                state == ReadinessState::Stale) &&
               frameTime.has_value() && validRange.has_value();
    }
};

enum class RequestUrgency
{
    Background = 0,
    Preroll,
    RenderCritical
};

enum class TimeSelection
{
    /// Must match target within acceptableRange tolerance; otherwise not ready.
    Exact = 0,
    /// Nearest available frame within acceptableRange tolerance is acceptable.
    NearestWithinTolerance,
    /// Live/latest semantics; frame may be Stale per policy.
    Latest
};

struct AcquireRequest
{
    double targetTime = 0.0;  // source timebase ticks
    MediaRange acceptableRange;
    TimeSelection timeSelection = TimeSelection::Exact;
    RequestUrgency urgency = RequestUrgency::RenderCritical;
    std::optional<double> deadlineSecondsFromNow;
    PlaneMask planeMask = PlaneMaskFromRole(PlaneRole::Color);
    std::optional<uint32_t> preferredProxyLevel;
};

struct SourceOpenRequest
{
    SourceKey key;
    /// Optional location/URI/asset path (may duplicate/refine key.resource).
    std::string location;
    std::map<std::string, VtValue> parameters;
    GpuBackend preferredBackend = GpuBackend::Unknown;
};

struct Diagnostic
{
    std::string code;
    std::string message;
    bool error = true;

    bool IsValid() const { return !code.empty(); }
};

namespace DiagnosticCodes
{
inline constexpr const char *SourceMissing = "DynamicTextureSourceMissing";
inline constexpr const char *SourceUnsupported = "DynamicTextureSourceUnsupported";
inline constexpr const char *SourceOpenFailed = "DynamicTextureSourceOpenFailed";
inline constexpr const char *UnsupportedPlane = "DynamicTextureUnsupportedPlane";
inline constexpr const char *UnsupportedBackend = "DynamicTextureUnsupportedBackend";
inline constexpr const char *InvalidPayload = "DynamicTextureInvalidPayload";
inline constexpr const char *StaleFrameUsed = "DynamicTextureStaleFrameUsed";
inline constexpr const char *FallbackUsed = "DynamicTextureFallbackUsed";
inline constexpr const char *PrerollMiss = "DynamicTexturePrerollMiss";
inline constexpr const char *LateFrame = "DynamicTextureLateFrame";
inline constexpr const char *LeaseStarvation = "DynamicTextureLeaseStarvation";
inline constexpr const char *SourceFailed = "DynamicTextureSourceFailed";
} // namespace DiagnosticCodes

// ===========================================================================
// GPU completion and frame leases
// ===========================================================================

enum class CompletionKind
{
    /// CPU data or already-synchronized GPU resource; no producer fence needed.
    Immediate = 0,
    NativeFence,
    NativeSemaphore,
    NativeEvent
};

struct GpuCompletion
{
    CompletionKind kind = CompletionKind::Immediate;
    GpuBackend backend = GpuBackend::Unknown;
    /// Backend-specific opaque completion handle (e.g. MTLSharedEvent,
    /// VkFence/VkSemaphore, Hgi future extension). Ownership remains with the
    /// producing lease/backend bridge until the consumer signals completion.
    uint64_t handle = 0;
    /// Optional secondary handle (e.g. event/semaphore for secondary plane).
    uint64_t auxiliaryHandle = 0;
    /// Timeline/fence value when applicable.
    uint64_t value = 0;

    bool IsImmediate() const { return kind == CompletionKind::Immediate; }
    bool IsValid() const
    {
        return kind == CompletionKind::Immediate || handle != 0;
    }
};

/// CPU-side pixel bytes. `owner` keeps the backing memory alive while the
/// lease is held; `data` points into it (or another owner-managed buffer).
struct CpuTexturePayload
{
    std::shared_ptr<const void> owner;
    const uint8_t *data = nullptr;
    size_t byteSize = 0;
    size_t rowStrideBytes = 0;
    size_t sliceStrideBytes = 0;

    bool IsValid() const { return data != nullptr && byteSize > 0; }
};

/// Zero-copy/native GPU payload. The contract deliberately keeps backend
/// handles opaque; a backend bridge/interpreter maps `backend`, `handleType`,
/// and `handles` to concrete Hgi/native texture objects.
struct GpuTexturePayload
{
    GpuBackend backend = GpuBackend::Unknown;
    /// e.g. "HgiTextureHandle", "MTLTexture", "IOSurface", "VkImage".
    TfToken handleType;
    /// One handle per plane/layer; primary/first plane first.
    std::vector<uint64_t> handles;
    uint64_t deviceHandle = 0;
    /// Retains the backend object/IOSurface/CVPixelBuffer until lease release.
    std::shared_ptr<const void> owner;
    bool zeroCopy = true;

    bool IsValid() const { return !handles.empty() && !handleType.IsEmpty(); }
};

using TextureData =
    std::variant<std::monostate, CpuTexturePayload, GpuTexturePayload>;

struct PlanePayload
{
    PlaneDescriptor descriptor;
    TextureData data;
    GpuCompletion completion;

    bool IsValid() const
    {
        if (!descriptor.IsValid()) {
            return false;
        }
        if (std::holds_alternative<CpuTexturePayload>(data)) {
            return std::get<CpuTexturePayload>(data).IsValid() &&
                   completion.IsValid();
        }
        if (std::holds_alternative<GpuTexturePayload>(data)) {
            return std::get<GpuTexturePayload>(data).IsValid() &&
                   completion.IsValid();
        }
        return false;
    }
    bool IsGpu() const { return std::holds_alternative<GpuTexturePayload>(data); }
    bool IsCpu() const { return std::holds_alternative<CpuTexturePayload>(data); }
};

/// Implemented by a provider/source to return buffers/surfaces to its pool or
/// release native references. Release() must be idempotent.
class LeaseReleaseToken
{
public:
    virtual ~LeaseReleaseToken() = default;
    virtual void Release() noexcept = 0;
};

/// Coherent frame bundle for one source/generation. Move-only so ownership and
/// GPU completion/release are unambiguous. Destructor releases if not already
/// explicitly released. Hold via shared_ptr if multiple owners are required.
class FrameLease
{
public:
    SourceKey sourceKey;
    double frameTime = 0.0;
    MediaRange validRange;
    uint64_t generation = 0;
    std::vector<PlanePayload> planes;
    std::shared_ptr<LeaseReleaseToken> releaseToken;

    FrameLease() = default;
    FrameLease(const FrameLease &) = delete;
    FrameLease &operator=(const FrameLease &) = delete;
    FrameLease(FrameLease &&) noexcept = default;
    FrameLease &operator=(FrameLease &&) noexcept = default;
    ~FrameLease() { Release(); }

    bool IsValid() const
    {
        return !_released && !planes.empty() && bool(releaseToken);
    }

    bool HasPlane(PlaneRole role) const
    {
        return FindPlane(role) != nullptr;
    }

    const PlanePayload *FindPlane(PlaneRole role) const
    {
        for (const PlanePayload &p : planes) {
            if (p.descriptor.role == role && p.IsValid()) {
                return &p;
            }
        }
        return nullptr;
    }

    PlanePayload *FindPlane(PlaneRole role)
    {
        for (PlanePayload &p : planes) {
            if (p.descriptor.role == role && p.IsValid()) {
                return &p;
            }
        }
        return nullptr;
    }

    /// Explicitly release after consumer GPU work using the resource has
    /// completed. Idempotent.
    void Release() noexcept
    {
        if (!_released && releaseToken) {
            _released = true;
            releaseToken->Release();
        }
        _released = true;
    }

    bool IsReleased() const { return _released; }

private:
    bool _released = false;
};

using ReadinessCallback = std::function<void(const Readiness &)>;
using SubscriptionId = uint64_t;

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE

#endif
