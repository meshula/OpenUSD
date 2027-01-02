//
// Copyright 2026
//
// Apple AVFoundation/VideoToolbox-backed file-video provider for the dynamic
// texture contract. Provider decode runs on a background worker thread and
// exposes decoded frames as CVPixelBuffer/IOSurface-backed GPU leases (or an
// explicit CPU RGBA fallback).
#ifndef USD_DYNAMIC_TEXTURES_FILE_VIDEO_PROVIDER_H
#define USD_DYNAMIC_TEXTURES_FILE_VIDEO_PROVIDER_H

#include "usdDynamicTextures/DynamicTextureContract.h"

#include <cstdint>
#include <memory>
#include <string>

#if defined(__APPLE__)
#include <CoreVideo/CoreVideo.h>
#endif

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

namespace FileVideoProviderNames
{
inline constexpr const char *FileVideo = "file-video";
inline constexpr const char *Video = "video";
inline constexpr const char *File = "file";
} // namespace FileVideoProviderNames

struct FileVideoOptions
{
    /// Return IOSurface/CVPixelBuffer-backed native YCbCr GPU payloads.
    /// When false, decode to CPU RGBA buffers (CPU fallback / non-Metal
    /// consumers).
    bool preferZeroCopy = true;
    /// If a zero-copy decode cannot produce an IOSurface-backed buffer,
    /// retry with the CPU RGBA path instead of failing the target.
    bool allowCPUFallback = true;
    /// Number of decoded frames retained in the source-local ring/cache.
    uint32_t cacheFrames = 4;
    /// Optional artificial decode delay (seconds); 0 in normal use. Useful
    /// for deterministic pending/preroll/hold-last-ready tests.
    double decodeDelaySeconds = 0.0;
};

struct FileVideoStats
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

/// File-backed video source (AVFoundation/VideoToolbox). All render-path
/// methods are non-blocking; decode happens on a per-source worker thread.
///
/// Zero-copy leases carry a PlanePayload with:
/// - role Color, planeCount == 2 (Y + interleaved CbCr), format layout
///   YCbCrY, dataType UNorm8, channelCount 3, bitDepth 8, colorSpace
///   Rec709, ycbcrMatrix BT709, ycbcrRange Limited, origin TopLeft,
///   encodingName "420v" or "422v" (or another CVPixelBuffer format token).
/// - GpuTexturePayload: backend Metal, handleType "CVPixelBuffer",
///   handles[0] is the CVPixelBufferRef pointer (valid while the lease and
///   GpuTexturePayload.owner are alive), owner retains the decoded frame,
///   zeroCopy == true.
/// - GpuCompletion Immediate: AVAssetReader returns only after the decoded
///   frame is ready; no producer GPU fence remains outstanding at handoff.
///
/// CPU fallback leases carry the same Color role with FourChannel RGBA8
/// sRGB pixels and CpuTexturePayload owner/data/rowStrideBytes.
class USD_DYNAMIC_TEXTURES_EXPORT FileVideoSource final
    : public DynamicTextureSource
{
public:
    FileVideoSource(
        SourceKey key,
        std::string filePath,
        FileVideoOptions options = FileVideoOptions());
    ~FileVideoSource() override;

    FileVideoSource(const FileVideoSource &) = delete;
    FileVideoSource &operator=(const FileVideoSource &) = delete;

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

    /// Metadata and diagnostics (stable after successful open).
    double GetDurationSeconds() const;
    double GetFrameRate() const;
    GfVec2i GetNativeDimensions() const;
    bool IsOpen() const;
    bool IsZeroCopyEnabled() const;
    std::string GetFilePath() const;
    std::string GetLastError() const;
    FileVideoStats GetStats() const;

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

class USD_DYNAMIC_TEXTURES_EXPORT FileVideoProvider final
    : public SourceProvider
{
public:
    std::string GetProviderName() const override
    {
        return FileVideoProviderNames::FileVideo;
    }
    bool CanResolve(const SourceOpenRequest &request) const override;
    std::shared_ptr<DynamicTextureSource> OpenSource(
        const SourceOpenRequest &request,
        Diagnostic *diagnostic) override;
};

/// Register the file-video provider (explicit `file-video://` / `video`
/// keys and legacy movie file extensions).
USD_DYNAMIC_TEXTURES_EXPORT
void RegisterFileVideoProvider(DynamicTextureRegistry &registry);

#if defined(__APPLE__)
inline CVPixelBufferRef FileVideoGetPixelBuffer(const PlanePayload &plane)
{
    if (!plane.IsGpu()) {
        return nullptr;
    }
    const GpuTexturePayload *gpu =
        std::get_if<GpuTexturePayload>(&plane.data);
    if (!gpu || gpu->handleType != TfToken("CVPixelBuffer") ||
        gpu->handles.empty()) {
        return nullptr;
    }
    return reinterpret_cast<CVPixelBufferRef>(
        static_cast<uintptr_t>(gpu->handles[0]));
}
#endif

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE

#endif // USD_DYNAMIC_TEXTURES_FILE_VIDEO_PROVIDER_H
