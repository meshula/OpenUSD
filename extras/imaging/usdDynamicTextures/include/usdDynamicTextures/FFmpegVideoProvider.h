//
// Copyright 2026
//
// FFmpeg/libavformat/libavcodec-backed file-video provider alternative to the
// Apple AVFoundation provider. Decode runs on a per-source background worker
// and exposes CPU RGBA payloads through the same dynamic texture contract and
// scheduler semantics (canonical seek, scrub/Flush coalescing, readiness,
// generations, leases, explicit diagnostics).
#ifndef USD_DYNAMIC_TEXTURES_FFMPEG_VIDEO_PROVIDER_H
#define USD_DYNAMIC_TEXTURES_FFMPEG_VIDEO_PROVIDER_H

#include "usdDynamicTextures/DynamicTextureContract.h"

#include <cstdint>
#include <memory>
#include <string>

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

namespace FFmpegVideoProviderNames
{
inline constexpr const char *FFmpegVideo = "ffmpeg-video";
inline constexpr const char *FFmpeg = "ffmpeg";
} // namespace FFmpegVideoProviderNames

struct FFmpegVideoOptions
{
    /// Number of decoded frames retained in the source-local cache.
    uint32_t cacheFrames = 4;
    /// If a caller requests a zero-copy/GPU backend but this FFmpeg provider
    /// only produces CPU RGBA payloads, allow opening with CPU frames. When
    /// false, OpenSource fails with an explicit UnsupportedBackend diagnostic.
    bool allowCPUFallback = true;
    /// Optional artificial decode delay (seconds); 0 in normal use. Useful
    /// for deterministic pending/preroll/hold-last-ready tests.
    double decodeDelaySeconds = 0.0;
    /// True when the open request asked for a zero-copy/GPU backend and was
    /// negotiated down to CPU payloads (recorded in cpuFallbackFrames).
    bool requestedZeroCopy = false;
};

struct FFmpegVideoStats
{
    uint64_t framesDecoded = 0;
    uint64_t framesReused = 0;
    uint64_t prefetchRequests = 0;
    uint64_t prefetchCoalesced = 0;
    uint64_t flushes = 0;
    uint64_t leasesCreated = 0;
    uint64_t leasesReleased = 0;
    uint64_t activeLeases = 0;
    uint64_t decodeFailures = 0;
    uint64_t cpuFallbackFrames = 0;
    double lastDecodeSeconds = 0.0;
    double maxDecodeSeconds = 0.0;
};

/// File-backed video source using FFmpeg/libavformat/libavcodec. All
/// render-path methods are non-blocking; decode happens on a per-source
/// worker thread.
///
/// Payloads are CPU RGBA8 Color planes (single plane, FourChannel, sRGB,
/// TopLeft, tightly packed rowStride = width * 4). `backend=metal` / GPU
/// requests negotiate to CPU when allowCPUFallback is true, or fail with an
/// explicit UnsupportedBackend diagnostic when it is false.
class USD_DYNAMIC_TEXTURES_EXPORT FFmpegVideoSource final
    : public DynamicTextureSource
{
public:
    FFmpegVideoSource(
        SourceKey key,
        std::string filePath,
        FFmpegVideoOptions options = FFmpegVideoOptions());
    ~FFmpegVideoSource() override;

    FFmpegVideoSource(const FFmpegVideoSource &) = delete;
    FFmpegVideoSource &operator=(const FFmpegVideoSource &) = delete;

    SourceKey GetKey() const override;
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

    double GetDurationSeconds() const;
    double GetFrameRate() const;
    GfVec2i GetNativeDimensions() const;
    bool IsOpen() const;
    /// FFmpeg provider currently produces CPU RGBA payloads only.
    bool IsZeroCopyEnabled() const;
    std::string GetFilePath() const;
    std::string GetLastError() const;
    FFmpegVideoStats GetStats() const;

    /// Blocking offline/test helper: issue a prefetch for targetTime and wait
    /// (up to timeoutSeconds) for a matching ready frame or failure. Must not
    /// be called on the render/commit thread.
    bool WaitForTargetReady(
        double targetTime,
        double timeoutSeconds = 5.0);

    static bool HasVideoFileExtension(const std::string &path);

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

class USD_DYNAMIC_TEXTURES_EXPORT FFmpegVideoProvider final
    : public SourceProvider
{
public:
    std::string GetProviderName() const override
    {
        return FFmpegVideoProviderNames::FFmpegVideo;
    }
    bool CanResolve(const SourceOpenRequest &request) const override;
    std::shared_ptr<DynamicTextureSource> OpenSource(
        const SourceOpenRequest &request,
        Diagnostic *diagnostic) override;
};

/// Register the FFmpeg-backed provider (`ffmpeg-video://`/`ffmpeg://` and
/// plain legacy video paths when no other provider claims them).
USD_DYNAMIC_TEXTURES_EXPORT
void RegisterFFmpegVideoProvider(DynamicTextureRegistry &registry);

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE

#endif // USD_DYNAMIC_TEXTURES_FFMPEG_VIDEO_PROVIDER_H
