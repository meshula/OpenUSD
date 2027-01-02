//
// Copyright 2026
//
// Synthetic dynamic texture providers/sources for contract/prototype tests:
// procedural timecode (8x8 bitmap font), procedural pattern, image sequence,
// and fake live-camera latest-frame source.
#ifndef USD_DYNAMIC_TEXTURES_SYNTHETIC_PROVIDERS_H
#define USD_DYNAMIC_TEXTURES_SYNTHETIC_PROVIDERS_H

#include "pxr/pxr.h"
#include "usdDynamicTextures/DynamicTextureContract.h"

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

namespace SyntheticProviderNames
{
inline constexpr const char *Timecode = "proc-timecode";
inline constexpr const char *Pattern = "proc-pattern";
inline constexpr const char *MultiPlane = "proc-multipane";
inline constexpr const char *Async = "proc-async";
inline constexpr const char *ImageSequence = "image-sequence";
inline constexpr const char *LiveCamera = "live-camera";
} // namespace SyntheticProviderNames

// ===========================================================================
// Timecode procedural (8x8 bitmap digits + colon)
// ===========================================================================

struct TimecodeFontOptions
{
    double frameRate = 24.0;
    /// Pixel scale for each 8x8 glyph cell (1 = 8px tall glyphs).
    uint32_t scale = 2;
    uint32_t padding = 2;
    /// 0 means auto-size from formatted text.
    uint32_t width = 0;
    uint32_t height = 0;
    std::array<uint8_t, 4> background{{ 8, 8, 12, 255 }};
    std::array<uint8_t, 4> foreground{{ 230, 255, 230, 255 }};
};

/// Formats "HH:MM:SS:FF" (24h wrap, two-digit fields).
std::string FormatTimecode(
    double seconds,
    double frameRate,
    uint64_t *frameOut = nullptr);

/// Renders the timecode text with an 8x8 bitmap digit/colon font into an
/// RGBA8 row-major buffer (row 0 = top). Width/height are resolved according
/// to TimecodeFontOptions and returned via outWidth/outHeight when non-null.
std::vector<uint8_t> RenderTimecodeRgba(
    double seconds,
    const TimecodeFontOptions &options,
    uint32_t *outWidth = nullptr,
    uint32_t *outHeight = nullptr,
    std::string *outText = nullptr,
    uint64_t *outFrame = nullptr);

class TimecodeProceduralSource final : public DynamicTextureSource
{
public:
    explicit TimecodeProceduralSource(
        SourceKey key,
        TimecodeFontOptions options = TimecodeFontOptions());

    SourceKey GetKey() const override { return _key; }
    SourceCapabilities GetCapabilities() const override;
    TimingHints GetTimingHints() const override;

    Readiness GetReadiness(
        double targetTime,
        const MediaRange &acceptableRange) const override;
    void Prefetch(const AcquireRequest &request) override;
    Readiness TryAcquire(
        const AcquireRequest &request,
        FrameLease *outLease) override;
    SubscriptionId Subscribe(ReadinessCallback callback) override;
    void Unsubscribe(SubscriptionId subscriptionId) override;
    void Flush(double newestTargetHint) override;

    const TimecodeFontOptions &GetOptions() const { return _options; }

private:
    uint64_t FrameIndexFor(double targetTime) const;
    MediaRange ValidRangeForFrame(uint64_t frame) const;
    uint32_t ResolvedWidth() const;
    uint32_t ResolvedHeight() const;

    SourceKey _key;
    TimecodeFontOptions _options;
    mutable std::mutex _mutex;
    bool _hasLast = false;
    uint64_t _lastFrame = 0;
    uint64_t _lastGeneration = 0;
    uint64_t _nextSubscription = 0;
};

class TimecodeProceduralProvider final : public SourceProvider
{
public:
    std::string GetProviderName() const override
    {
        return SyntheticProviderNames::Timecode;
    }
    bool CanResolve(const SourceOpenRequest &request) const override;
    std::shared_ptr<DynamicTextureSource> OpenSource(
        const SourceOpenRequest &request,
        Diagnostic *diagnostic) override;
};

// ===========================================================================
// Procedural pattern (gradient/checker)
// ===========================================================================

enum class ProceduralPatternMode
{
    Gradient = 0,
    Checker
};

struct ProceduralPatternOptions
{
    double frameRate = 24.0;
    uint32_t width = 64;
    uint32_t height = 64;
    ProceduralPatternMode mode = ProceduralPatternMode::Gradient;
};

class PatternProceduralSource final : public DynamicTextureSource
{
public:
    explicit PatternProceduralSource(
        SourceKey key,
        ProceduralPatternOptions options = ProceduralPatternOptions());

    SourceKey GetKey() const override { return _key; }
    SourceCapabilities GetCapabilities() const override;
    TimingHints GetTimingHints() const override;

    Readiness GetReadiness(
        double targetTime,
        const MediaRange &acceptableRange) const override;
    void Prefetch(const AcquireRequest &request) override;
    Readiness TryAcquire(
        const AcquireRequest &request,
        FrameLease *outLease) override;
    SubscriptionId Subscribe(ReadinessCallback callback) override;
    void Unsubscribe(SubscriptionId subscriptionId) override;
    void Flush(double newestTargetHint) override;

    const ProceduralPatternOptions &GetOptions() const { return _options; }

private:
    uint64_t FrameIndexFor(double targetTime) const;
    MediaRange ValidRangeForFrame(uint64_t frame) const;
    std::vector<uint8_t> RenderFrame(uint64_t frame) const;

    SourceKey _key;
    ProceduralPatternOptions _options;
    mutable std::mutex _mutex;
    bool _hasLast = false;
    uint64_t _lastFrame = 0;
    uint64_t _lastGeneration = 0;
    uint64_t _nextSubscription = 0;
};

class PatternProceduralProvider final : public SourceProvider
{
public:
    std::string GetProviderName() const override
    {
        return SyntheticProviderNames::Pattern;
    }
    bool CanResolve(const SourceOpenRequest &request) const override;
    std::shared_ptr<DynamicTextureSource> OpenSource(
        const SourceOpenRequest &request,
        Diagnostic *diagnostic) override;
};

// ===========================================================================
// Multi-plane procedural (color + alpha + depth)
// ===========================================================================

struct MultiPlaneProceduralOptions
{
    double frameRate = 24.0;
    uint32_t width = 16;
    uint32_t height = 16;
};

class MultiPlaneProceduralSource final : public DynamicTextureSource
{
public:
    explicit MultiPlaneProceduralSource(
        SourceKey key,
        MultiPlaneProceduralOptions options = MultiPlaneProceduralOptions());

    SourceKey GetKey() const override { return _key; }
    SourceCapabilities GetCapabilities() const override;
    TimingHints GetTimingHints() const override;

    Readiness GetReadiness(
        double targetTime,
        const MediaRange &acceptableRange) const override;
    void Prefetch(const AcquireRequest &request) override;
    Readiness TryAcquire(
        const AcquireRequest &request,
        FrameLease *outLease) override;
    SubscriptionId Subscribe(ReadinessCallback callback) override;
    void Unsubscribe(SubscriptionId subscriptionId) override;
    void Flush(double newestTargetHint) override;

    const MultiPlaneProceduralOptions &GetOptions() const { return _options; }

private:
    uint64_t FrameIndexFor(double targetTime) const;
    MediaRange ValidRangeForFrame(uint64_t frame) const;

    SourceKey _key;
    MultiPlaneProceduralOptions _options;
    mutable std::mutex _mutex;
    bool _hasLast = false;
    uint64_t _lastFrame = 0;
    uint64_t _lastGeneration = 0;
    uint64_t _nextSubscription = 0;
};

class MultiPlaneProceduralProvider final : public SourceProvider
{
public:
    std::string GetProviderName() const override
    {
        return SyntheticProviderNames::MultiPlane;
    }
    bool CanResolve(const SourceOpenRequest &request) const override;
    std::shared_ptr<DynamicTextureSource> OpenSource(
        const SourceOpenRequest &request,
        Diagnostic *diagnostic) override;
};

// ===========================================================================
// Async procedural with controllable pending/complete/fail and fake GPU fence
// ===========================================================================

struct AsyncProceduralOptions
{
    double frameRate = 24.0;
    uint32_t width = 16;
    uint32_t height = 16;
};

class AsyncProceduralSource final : public DynamicTextureSource
{
public:
    explicit AsyncProceduralSource(
        SourceKey key,
        AsyncProceduralOptions options = AsyncProceduralOptions());

    SourceKey GetKey() const override { return _key; }
    SourceCapabilities GetCapabilities() const override;
    TimingHints GetTimingHints() const override;

    Readiness GetReadiness(
        double targetTime,
        const MediaRange &acceptableRange) const override;
    void Prefetch(const AcquireRequest &request) override;
    Readiness TryAcquire(
        const AcquireRequest &request,
        FrameLease *outLease) override;
    SubscriptionId Subscribe(ReadinessCallback callback) override;
    void Unsubscribe(SubscriptionId subscriptionId) override;
    void Flush(double newestTargetHint) override;

    /// Test/host controls: resolve the currently pending request into a Ready
    /// synthetic GPU lease with a fake native completion fence.
    void CompletePendingFrame();
    void Fail(const std::string &reason = "synthetic async failure");
    void Reset();

    bool IsPending() const;
    bool IsFailed() const;
    bool HasReadyFrame() const;
    uint64_t GetGeneration() const;
    int PrefetchCount() const;

private:
    Readiness ComputeReadiness(
        double targetTime,
        const MediaRange &acceptableRange) const;
    MediaRange ValidRangeFor(double frameTime) const;

    SourceKey _key;
    AsyncProceduralOptions _options;
    mutable std::mutex _mutex;
    bool _pending = false;
    bool _ready = false;
    bool _failed = false;
    double _pendingTarget = 0.0;
    double _readyTarget = 0.0;
    uint64_t _generation = 0;
    uint64_t _nextSubscription = 0;
    int _prefetchCount = 0;
    std::string _failureReason;
    std::vector<std::pair<SubscriptionId, ReadinessCallback>> _callbacks;
};

class AsyncProceduralProvider final : public SourceProvider
{
public:
    std::string GetProviderName() const override
    {
        return SyntheticProviderNames::Async;
    }
    bool CanResolve(const SourceOpenRequest &request) const override;
    std::shared_ptr<DynamicTextureSource> OpenSource(
        const SourceOpenRequest &request,
        Diagnostic *diagnostic) override;
};

// ===========================================================================
// Deterministic synthetic image sequence
// ===========================================================================

struct ImageSequenceOptions
{
    double frameRate = 24.0;
    uint32_t frameCount = 24;
    uint32_t width = 32;
    uint32_t height = 32;
};

class ImageSequenceSource final : public DynamicTextureSource
{
public:
    explicit ImageSequenceSource(
        SourceKey key,
        ImageSequenceOptions options = ImageSequenceOptions());

    SourceKey GetKey() const override { return _key; }
    SourceCapabilities GetCapabilities() const override;
    TimingHints GetTimingHints() const override;

    Readiness GetReadiness(
        double targetTime,
        const MediaRange &acceptableRange) const override;
    void Prefetch(const AcquireRequest &request) override;
    Readiness TryAcquire(
        const AcquireRequest &request,
        FrameLease *outLease) override;
    SubscriptionId Subscribe(ReadinessCallback callback) override;
    void Unsubscribe(SubscriptionId subscriptionId) override;
    void Flush(double newestTargetHint) override;

    const ImageSequenceOptions &GetOptions() const { return _options; }

private:
    bool FrameForTarget(double targetTime, uint64_t *frameOut) const;
    MediaRange ValidRangeForFrame(uint64_t frame) const;
    std::vector<uint8_t> RenderFrame(uint64_t frame) const;

    SourceKey _key;
    ImageSequenceOptions _options;
    mutable std::mutex _mutex;
    bool _hasLast = false;
    uint64_t _lastFrame = 0;
    uint64_t _lastGeneration = 0;
    uint64_t _nextSubscription = 0;
};

class ImageSequenceProvider final : public SourceProvider
{
public:
    std::string GetProviderName() const override
    {
        return SyntheticProviderNames::ImageSequence;
    }
    bool CanResolve(const SourceOpenRequest &request) const override;
    std::shared_ptr<DynamicTextureSource> OpenSource(
        const SourceOpenRequest &request,
        Diagnostic *diagnostic) override;
};

// ===========================================================================
// Fake live camera (latest-frame-only, push-driven)
// ===========================================================================

struct LiveCameraOptions
{
    uint32_t width = 64;
    uint32_t height = 64;
    double nominalFrameRate = 30.0;
    double staleToleranceSeconds = 0.5;
};

class LiveCameraSource final : public DynamicTextureSource
{
public:
    explicit LiveCameraSource(
        SourceKey key,
        LiveCameraOptions options = LiveCameraOptions());

    SourceKey GetKey() const override { return _key; }
    SourceCapabilities GetCapabilities() const override;
    TimingHints GetTimingHints() const override;

    Readiness GetReadiness(
        double targetTime,
        const MediaRange &acceptableRange) const override;
    void Prefetch(const AcquireRequest &request) override;
    Readiness TryAcquire(
        const AcquireRequest &request,
        FrameLease *outLease) override;
    SubscriptionId Subscribe(ReadinessCallback callback) override;
    void Unsubscribe(SubscriptionId subscriptionId) override;
    void Flush(double newestTargetHint) override;

    /// Host/capture simulator pushes a new latest frame. Generation increases
    /// monotonically and subscribed readiness callbacks are invoked (outside
    /// the source lock).
    void PushFrame(double captureTimeSeconds, uint32_t seed = 0);

    const LiveCameraOptions &GetOptions() const { return _options; }
    uint64_t GetFrameGeneration() const;

private:
    struct LatestFrame
    {
        bool valid = false;
        double captureTime = 0.0;
        uint64_t generation = 0;
        uint32_t seed = 0;
        std::shared_ptr<std::vector<uint8_t>> pixels;
    };

    Readiness ComputeReadiness(
        const LatestFrame &frame,
        double targetTime,
        const MediaRange &acceptableRange) const;
    MediaRange ComputeValidRange(const LatestFrame &frame) const;
    std::shared_ptr<std::vector<uint8_t>> RenderFrame(uint32_t seed) const;

    SourceKey _key;
    LiveCameraOptions _options;
    mutable std::mutex _mutex;
    LatestFrame _latest;
    uint64_t _nextGeneration = 0;
    uint64_t _nextSubscription = 0;
    std::vector<std::pair<SubscriptionId, ReadinessCallback>> _callbacks;
};

class LiveCameraProvider final : public SourceProvider
{
public:
    std::string GetProviderName() const override
    {
        return SyntheticProviderNames::LiveCamera;
    }
    bool CanResolve(const SourceOpenRequest &request) const override;
    std::shared_ptr<DynamicTextureSource> OpenSource(
        const SourceOpenRequest &request,
        Diagnostic *diagnostic) override;
};

/// Convenience: register all synthetic providers on a session registry.
void RegisterSyntheticProviders(DynamicTextureRegistry &registry);

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE

#endif
