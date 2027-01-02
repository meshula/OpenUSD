//
// Copyright 2026
//
// Apple AVFoundation/VideoToolbox-backed file-video provider for the dynamic
// texture contract. Decode runs on a background worker; leases retain decoded
// CVPixelBuffer/IOSurface-backed frames (zero-copy GPU payload) or RGBA CPU
// pixels (explicit fallback). No process-global playback/time registry: each
// FileVideoSource owns its decode session and cache.
#include "usdDynamicTextures/FileVideoProvider.h"

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#import <VideoToolbox/VideoToolbox.h>

#include "pxr/base/arch/fileSystem.h"
#include "pxr/base/tf/diagnostic.h"
#include "pxr/base/tf/stringUtils.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

namespace {

constexpr double kFrameEps = 1e-6;
constexpr int64_t kMaxForwardSkipFrames = 12;

std::string Lower(std::string value)
{
    for (char &c : value) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return value;
}

bool GetBoolParam(
    const SourceOpenRequest &request,
    const char *name,
    bool *out)
{
    auto it = request.parameters.find(name);
    if (it == request.parameters.end() || !out) {
        return false;
    }
    if (it->second.IsHolding<bool>()) {
        *out = it->second.UncheckedGet<bool>();
        return true;
    }
    if (it->second.IsHolding<std::string>()) {
        const std::string value =
            Lower(it->second.UncheckedGet<std::string>());
        if (value == "1" || value == "true" || value == "yes") {
            *out = true;
            return true;
        }
        if (value == "0" || value == "false" || value == "no") {
            *out = false;
            return true;
        }
    }
    return false;
}

bool GetStringParam(
    const SourceOpenRequest &request,
    const char *name,
    std::string *out)
{
    auto it = request.parameters.find(name);
    if (it == request.parameters.end() || !out ||
        !it->second.IsHolding<std::string>()) {
        return false;
    }
    *out = it->second.UncheckedGet<std::string>();
    return true;
}

bool GetUIntParam(
    const SourceOpenRequest &request,
    const char *name,
    uint32_t *out)
{
    auto it = request.parameters.find(name);
    if (it == request.parameters.end() || !out) {
        return false;
    }
    const VtValue &v = it->second;
    double value = 0.0;
    if (v.IsHolding<double>()) {
        value = v.UncheckedGet<double>();
    } else if (v.IsHolding<int>()) {
        value = double(v.UncheckedGet<int>());
    } else if (v.IsHolding<long>()) {
        value = double(v.UncheckedGet<long>());
    } else if (v.IsHolding<uint32_t>()) {
        value = double(v.UncheckedGet<uint32_t>());
    } else if (v.IsHolding<std::string>()) {
        const std::string s = v.UncheckedGet<std::string>();
        char *end = nullptr;
        value = std::strtod(s.c_str(), &end);
        if (end == s.c_str() || !end || *end != '\0') {
            return false;
        }
    } else {
        return false;
    }
    if (!std::isfinite(value) || value < 0.0 ||
        value > double(std::numeric_limits<uint32_t>::max())) {
        return false;
    }
    *out = static_cast<uint32_t>(std::llround(value));
    return true;
}

std::string StripFileScheme(const std::string &path)
{
    if (path.rfind("file://", 0) == 0) {
        return path.substr(7);
    }
    return path;
}

std::string ResourcePathFromRequest(const SourceOpenRequest &request)
{
    std::string path = request.key.resource;
    if (path.empty()) {
        path = request.location;
        const std::string lower = Lower(path);
        const std::string prefixes[] = {
            "file-video://", "video://", "file://"
        };
        for (const std::string &prefix : prefixes) {
            if (lower.rfind(prefix, 0) == 0) {
                path = path.substr(prefix.size());
                break;
            }
        }
    }
    path = StripFileScheme(path);
    const std::size_t query = path.find('?');
    if (query != std::string::npos) {
        path = path.substr(0, query);
    }
    return path;
}

} // namespace

// ===========================================================================
// Impl: decode worker, cache, readiness, leases
// ===========================================================================

struct FileVideoSource::Impl
{
    struct SharedStats
    {
        mutable std::mutex mutex;
        FileVideoStats stats;
    };

    struct DecodedFrame
    {
        uint64_t generation = 0;
        int64_t frameIndex = -1;
        double pts = 0.0;
        double duration = 0.0;
        int width = 0;
        int height = 0;
        bool chroma420 = false;
        bool zeroCopy = false;
        OSType pixelFormat = 0;
        CVPixelBufferRef pixelBuffer = nullptr;
        std::shared_ptr<std::vector<uint8_t>> cpuPixels;

        ~DecodedFrame()
        {
            if (pixelBuffer) {
                CVPixelBufferRelease(pixelBuffer);
                pixelBuffer = nullptr;
            }
        }

        MediaRange ValidRange() const
        {
            MediaRange range;
            range.start = pts;
            range.end = pts + duration;
            return range;
        }
    };

    class LeaseToken final : public LeaseReleaseToken
    {
    public:
        LeaseToken(
            std::shared_ptr<DecodedFrame> frame,
            std::shared_ptr<SharedStats> stats)
          : _frame(std::move(frame))
          , _stats(std::move(stats))
        {
        }

        ~LeaseToken() override
        {
            Release();
        }

        void Release() noexcept override
        {
            bool expected = false;
            if (!_released.compare_exchange_strong(expected, true)) {
                return;
            }
            _frame.reset();
            if (_stats) {
                std::lock_guard<std::mutex> lock(_stats->mutex);
                if (_stats->stats.activeLeases > 0) {
                    --_stats->stats.activeLeases;
                }
                ++_stats->stats.leasesReleased;
            }
        }

    private:
        std::atomic<bool> _released{ false };
        std::shared_ptr<DecodedFrame> _frame;
        std::shared_ptr<SharedStats> _stats;
    };

    struct PendingRequest
    {
        double target = 0.0;
        RequestUrgency urgency = RequestUrgency::RenderCritical;
        uint64_t epoch = 0;
    };

    Impl(
        SourceKey key,
        std::string filePath,
        FileVideoOptions options)
      : _key(std::move(key))
      , _filePath(std::move(filePath))
      , _options(options)
    {
        _options.cacheFrames = std::max<uint32_t>(1, _options.cacheFrames);
        _cacheLimit = _options.cacheFrames;
        _sharedStats = std::make_shared<SharedStats>();
    }

    ~Impl()
    {
        Shutdown();
    }

    SourceKey _key;
    std::string _filePath;
    FileVideoOptions _options;
    uint32_t _cacheLimit = 4;

    // Metadata, immutable after Open().
    bool _open = false;
    bool _isProRes = false;
    bool _hasAlpha = false;
    double _duration = 0.0;
    double _fps = 24.0;
    int _width = 0;
    int _height = 0;
    int _totalFrames = 0;
    OSType _gpuPixelFormat =
        kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    SourceCapabilities _capabilities;
    TimingHints _hints;

    // ObjC objects. Worker thread owns reader/output; asset/track immutable
    // after Open(). Compiled with ARC, so strong members are managed.
    AVURLAsset *__strong _asset = nil;
    AVAssetTrack *__strong _track = nil;
    AVAssetReader *__strong _reader = nil;
    AVAssetReaderTrackOutput *__strong _output = nil;
    uint64_t _readerEpoch = 0;
    bool _readerZeroCopy = false;
    int64_t _lastDecodedFrame = -1;

    mutable std::mutex _mutex;
    std::condition_variable _cv;
    std::thread _worker;
    bool _stop = false;
    bool _workerStarted = false;

    std::vector<PendingRequest> _pending;
    bool _decoding = false;
    double _decodingTarget = 0.0;
    uint64_t _decodingEpoch = 0;
    std::atomic<uint64_t> _epoch{0};

    std::deque<std::shared_ptr<DecodedFrame>> _cache;
    uint64_t _nextGeneration = 0;
    bool _lastDecodeFailed = false;
    bool _lastOutOfRange = false;
    bool _hasFailedTarget = false;
    double _lastFailedTarget = 0.0;
    std::string _lastError;
    uint64_t _nextSubscription = 0;
    std::vector<std::pair<SubscriptionId, ReadinessCallback>> _callbacks;

    std::shared_ptr<SharedStats> _sharedStats;

    // -----------------------------------------------------------------------
    // Metadata/configuration
    // -----------------------------------------------------------------------

    bool Open()
    {
        if (_filePath.empty()) {
            _lastError = "empty file-video path";
            return false;
        }
        if (ArchFileAccess(_filePath.c_str(), R_OK) != 0) {
            _lastError = "video file not found or unreadable: " + _filePath;
            return false;
        }

        NSURL *url = [NSURL fileURLWithPath:
            [NSString stringWithUTF8String:_filePath.c_str()]];
        if (!url) {
            _lastError = "invalid file URL for: " + _filePath;
            return false;
        }
        _asset = [[AVURLAsset alloc] initWithURL:url
            options:@{
                AVURLAssetPreferPreciseDurationAndTimingKey: @YES
            }];
        if (!_asset) {
            _lastError = "could not create AVURLAsset for: " + _filePath;
            return false;
        }

        __block NSArray<AVAssetTrack *> *tracks = nil;
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        [_asset loadTracksWithMediaType:AVMediaTypeVideo
            completionHandler:
                ^(NSArray<AVAssetTrack *> *loaded, NSError * /* error */) {
                    tracks = loaded;
                    dispatch_semaphore_signal(sem);
                }];
        dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
        if (!tracks || tracks.count == 0) {
            _lastError = "no video track in: " + _filePath;
            return false;
        }
        _track = tracks.firstObject;
        if (!_track) {
            _lastError = "no video track in: " + _filePath;
            return false;
        }

        const double nominalFps = double(_track.nominalFrameRate);
        _fps = (std::isfinite(nominalFps) && nominalFps > 0.0)
            ? nominalFps : 24.0;
        _duration = CMTimeGetSeconds(_asset.duration);
        if (!std::isfinite(_duration) || _duration <= 0.0) {
            const CMTime trackDuration = _track.timeRange.duration;
            _duration = CMTimeGetSeconds(trackDuration);
        }
        if (!std::isfinite(_duration) || _duration <= 0.0) {
            _lastError = "video has invalid duration: " + _filePath;
            return false;
        }
        _width = int(std::abs(_track.naturalSize.width));
        _height = int(std::abs(_track.naturalSize.height));
        if (_width <= 0 || _height <= 0) {
            _lastError = "video has invalid dimensions: " + _filePath;
            return false;
        }
        _totalFrames = std::max<int>(
            1, int(std::llround(_duration * _fps)));

        _isProRes = false;
        for (id descObj in _track.formatDescriptions) {
            CMFormatDescriptionRef desc =
                (__bridge CMFormatDescriptionRef)descObj;
            switch (CMFormatDescriptionGetMediaSubType(desc)) {
                case kCMVideoCodecType_AppleProRes4444XQ:
                case kCMVideoCodecType_AppleProRes4444:
                case kCMVideoCodecType_AppleProRes422HQ:
                case kCMVideoCodecType_AppleProRes422:
                case kCMVideoCodecType_AppleProRes422LT:
                case kCMVideoCodecType_AppleProRes422Proxy:
                    _isProRes = true;
                    break;
                default:
                    break;
            }
        }
        _hasAlpha = [_track hasMediaCharacteristic:
            AVMediaCharacteristicContainsAlphaChannel];
        _gpuPixelFormat = _isProRes
            ? kCVPixelFormatType_422YpCbCr8BiPlanarVideoRange
            : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;

        _capabilities = SourceCapabilities();
        _capabilities.kind = SourceKind::FileVideo;
        _capabilities.seekable = true;
        _capabilities.deterministic = true;
        _capabilities.realtime = false;
        _capabilities.latestFrameOnly = false;
        _capabilities.timeBase = TimeBase{ 1.0, "seconds" };
        _capabilities.nominalFrameRate = _fps;
        _capabilities.planes = PlaneMaskFromRole(PlaneRole::Color);
        _capabilities.maxInFlightRequests = 2;
        _capabilities.maxInFlightFrames = _cacheLimit;

        PlaneDescriptor color;
        color.role = PlaneRole::Color;
        color.dimensions = GfVec2i(_width, _height);
        if (_options.preferZeroCopy) {
            color.planeCount = 2;
            color.format.layout = PlaneLayout::YCbCrY;
            color.format.dataType = PlaneDataType::UNorm8;
            color.format.channelCount = 3;
            color.format.bitDepth = 8;
            color.format.colorSpace = ColorSpace::Rec709;
            color.format.ycbcrMatrix = YCbCrMatrix::BT709;
            color.format.ycbcrRange = YCbCrRange::Limited;
            color.format.origin = TextureOrigin::TopLeft;
            color.format.encodingName = TfToken(
                _isProRes ? "422v" : "420v");
            _capabilities.supportedBackends = { GpuBackend::Metal };
        } else {
            color.planeCount = 1;
            color.format.layout = PlaneLayout::FourChannel;
            color.format.dataType = PlaneDataType::UNorm8;
            color.format.channelCount = 4;
            color.format.bitDepth = 8;
            color.format.colorSpace = ColorSpace::sRGB;
            color.format.origin = TextureOrigin::TopLeft;
            _capabilities.supportedBackends = {
                GpuBackend::OpenGL, GpuBackend::Hgi, GpuBackend::Metal
            };
        }
        _capabilities.planeDescriptors.push_back(color);

        ProxyLevel proxy;
        proxy.level = 0;
        proxy.width = uint32_t(_width);
        proxy.height = uint32_t(_height);
        proxy.estimatedByteSize =
            size_t(_width) * size_t(_height) * size_t(_options.preferZeroCopy ? 2 : 4);
        _capabilities.proxyLadder.push_back(proxy);
        _capabilities.staleToleranceSeconds = 0.0;

        _hints = TimingHints();
        _hints.latency.minSeconds = 0.002;
        _hints.latency.typicalSeconds = 0.012;
        _hints.latency.maxSeconds = 0.050;
        _hints.seekLatencySeconds = 0.050;
        _hints.preroll.frames = 2;
        _hints.preroll.seconds = 2.0 / _fps;
        _hints.preroll.keyframeIntervalSeconds = 12.0 / _fps;
        _hints.preferredLookaheadSeconds = std::max(0.10, 4.0 / _fps);
        _hints.cache.recommendedCacheFrames = _cacheLimit;
        _hints.cache.recommendedCacheBytes =
            size_t(_width) * size_t(_height) * size_t(_cacheLimit) *
            size_t(_options.preferZeroCopy ? 2 : 4);

        _open = true;
        return true;
    }

    void StartWorker()
    {
        if (!_open || _workerStarted) {
            return;
        }
        _workerStarted = true;
        _worker = std::thread([this]() { WorkerLoop(); });
    }

    void Shutdown()
    {
        if (_workerStarted) {
            {
                std::lock_guard<std::mutex> lock(_mutex);
                _stop = true;
                _pending.clear();
            }
            _cv.notify_all();
            if (_worker.joinable()) {
                _worker.join();
            }
            _workerStarted = false;
        }
        CloseReader();
        {
            std::lock_guard<std::mutex> lock(_sharedStats->mutex);
            _sharedStats->stats.activeLeases = 0;
        }
    }

    void UpdateStats(const std::function<void(FileVideoStats &)> &fn)
    {
        std::lock_guard<std::mutex> lock(_sharedStats->mutex);
        fn(_sharedStats->stats);
    }

    int64_t FrameIndexForTarget(double target) const
    {
        if (!std::isfinite(target) || target < 0.0 || _fps <= 0.0) {
            return -1;
        }
        const double raw = std::floor(target * _fps + kFrameEps);
        if (raw < 0.0) {
            return -1;
        }
        if (raw > double(std::numeric_limits<int64_t>::max() / 2)) {
            return std::numeric_limits<int64_t>::max() / 2;
        }
        return static_cast<int64_t>(raw);
    }

    // -----------------------------------------------------------------------
    // Worker-only decode session
    // -----------------------------------------------------------------------

    void CloseReader()
    {
        if (_reader) {
            [_reader cancelReading];
        }
        _reader = nil;
        _output = nil;
        _lastDecodedFrame = -1;
    }

    NSDictionary *OutputSettings(bool zeroCopy) const
    {
        if (zeroCopy) {
            return @{
                (__bridge NSString *)kCVPixelBufferPixelFormatTypeKey:
                    @(_gpuPixelFormat),
                (__bridge NSString *)
                    kCVPixelBufferMetalCompatibilityKey: @YES,
                (__bridge NSString *)
                    kCVPixelBufferIOSurfacePropertiesKey: @{}
            };
        }
        return @{
            (__bridge NSString *)kCVPixelBufferPixelFormatTypeKey:
                @(kCVPixelFormatType_32BGRA)
        };
    }

    bool OpenReaderAtFrame(
        int64_t requestedFrame,
        bool zeroCopy,
        uint64_t epoch,
        std::string *error)
    {
        CloseReader();

        _reader = [[AVAssetReader alloc] initWithAsset:_asset error:nil];
        if (!_reader) {
            if (error) {
                *error = "failed to create AVAssetReader for " + _filePath;
            }
            return false;
        }
        const double startSeconds =
            std::max(0.0, double(requestedFrame) / _fps);
        _reader.timeRange = CMTimeRangeMake(
            CMTimeMakeWithSeconds(startSeconds, 600),
            kCMTimePositiveInfinity);
        _output = [[AVAssetReaderTrackOutput alloc]
            initWithTrack:_track
            outputSettings:OutputSettings(zeroCopy)];
        _output.alwaysCopiesSampleData = NO;
        if (!_output || ![_reader canAddOutput:_output]) {
            if (error) {
                *error = "failed to configure AVAssetReaderTrackOutput";
            }
            CloseReader();
            return false;
        }
        [_reader addOutput:_output];
        if (![_reader startReading]) {
            NSError *readerError = _reader.error;
            if (error) {
                *error = readerError
                    ? std::string("AVAssetReader failed: ") +
                        readerError.localizedDescription.UTF8String
                    : "AVAssetReader failed to start";
            }
            CloseReader();
            return false;
        }
        _readerEpoch = epoch;
        _readerZeroCopy = zeroCopy;
        _lastDecodedFrame = -1;
        return true;
    }

    std::shared_ptr<DecodedFrame> BuildFrame(
        CVPixelBufferRef pixelBuffer,
        int64_t sampleFrame,
        double pts,
        double duration,
        bool zeroCopy,
        std::string *error)
    {
        if (!pixelBuffer) {
            if (error) {
                *error = "decoded sample had no pixel buffer";
            }
            return nullptr;
        }
        const int width = int(CVPixelBufferGetWidth(pixelBuffer));
        const int height = int(CVPixelBufferGetHeight(pixelBuffer));
        if (width <= 0 || height <= 0) {
            if (error) {
                *error = "decoded pixel buffer has invalid dimensions";
            }
            CVPixelBufferRelease(pixelBuffer);
            return nullptr;
        }

        auto frame = std::make_shared<DecodedFrame>();
        frame->frameIndex = sampleFrame;
        frame->pts = pts;
        frame->duration = duration;
        frame->width = width;
        frame->height = height;
        frame->pixelFormat =
            OSType(CVPixelBufferGetPixelFormatType(pixelBuffer));

        if (zeroCopy) {
            const size_t planeCount =
                CVPixelBufferGetPlaneCount(pixelBuffer);
            IOSurfaceRef surface = CVPixelBufferGetIOSurface(pixelBuffer);
            if (!CVPixelBufferIsPlanar(pixelBuffer) ||
                planeCount < 2 || !surface) {
                if (error) {
                    *error =
                        "decoded frame is not an IOSurface-backed biplanar "
                        "CVPixelBuffer";
                }
                CVPixelBufferRelease(pixelBuffer);
                return nullptr;
            }
            frame->zeroCopy = true;
            frame->chroma420 =
                CVPixelBufferGetHeightOfPlane(pixelBuffer, 1) <
                CVPixelBufferGetHeightOfPlane(pixelBuffer, 0);
            frame->pixelBuffer = pixelBuffer; // owns retained reference
            return frame;
        }

        // CPU fallback: copy BGRA into tightly packed RGBA8.
        const CVReturn lockStatus = CVPixelBufferLockBaseAddress(
            pixelBuffer, kCVPixelBufferLock_ReadOnly);
        if (lockStatus != kCVReturnSuccess) {
            if (error) {
                *error = "failed to lock decoded CVPixelBuffer for CPU copy";
            }
            CVPixelBufferRelease(pixelBuffer);
            return nullptr;
        }
        const uint8_t *base = static_cast<const uint8_t *>(
            CVPixelBufferGetBaseAddress(pixelBuffer));
        const size_t stride = CVPixelBufferGetBytesPerRow(pixelBuffer);
        if (!base) {
            CVPixelBufferUnlockBaseAddress(
                pixelBuffer, kCVPixelBufferLock_ReadOnly);
            if (error) {
                *error = "decoded CVPixelBuffer has no base address";
            }
            CVPixelBufferRelease(pixelBuffer);
            return nullptr;
        }
        auto rgba = std::make_shared<std::vector<uint8_t>>(
            size_t(width) * size_t(height) * 4u);
        for (int y = 0; y < height; ++y) {
            const uint8_t *src = base + size_t(y) * stride;
            uint8_t *dst = rgba->data() + size_t(y) * size_t(width) * 4u;
            for (int x = 0; x < width; ++x) {
                dst[0] = src[2]; // B -> R
                dst[1] = src[1]; // G -> G
                dst[2] = src[0]; // R -> B
                dst[3] = src[3]; // A
                src += 4;
                dst += 4;
            }
        }
        CVPixelBufferUnlockBaseAddress(
            pixelBuffer, kCVPixelBufferLock_ReadOnly);
        CVPixelBufferRelease(pixelBuffer);

        frame->zeroCopy = false;
        frame->cpuPixels = std::move(rgba);
        return frame;
    }

    std::shared_ptr<DecodedFrame> DecodeFrameAt(
        double targetSeconds,
        bool zeroCopy,
        uint64_t epoch,
        std::string *error,
        bool *outOfRange)
    {
        if (outOfRange) {
            *outOfRange = false;
        }
        const int64_t requestedFrame = FrameIndexForTarget(targetSeconds);
        if (requestedFrame < 0 || requestedFrame >= _totalFrames) {
            if (outOfRange) {
                *outOfRange = true;
            }
            if (error) {
                *error = "target time outside video duration";
            }
            return nullptr;
        }

        const bool canReuseReader =
            _reader && _output && _readerZeroCopy == zeroCopy &&
            _readerEpoch == epoch &&
            requestedFrame >= _lastDecodedFrame &&
            (requestedFrame - _lastDecodedFrame) <= kMaxForwardSkipFrames;
        if (!canReuseReader) {
            if (!OpenReaderAtFrame(requestedFrame, zeroCopy, epoch, error)) {
                return nullptr;
            }
        }

        while (true) {
            if (_epoch.load(std::memory_order_acquire) != epoch) {
                if (error) {
                    *error = "decode cancelled by flush";
                }
                CloseReader();
                return nullptr;
            }
            CMSampleBufferRef sample = [_output copyNextSampleBuffer];
            if (!sample) {
                const AVAssetReaderStatus status = _reader.status;
                if (status == AVAssetReaderStatusFailed) {
                    NSError *readerError = _reader.error;
                    if (error) {
                        *error = readerError
                            ? std::string("video decode failed: ") +
                                readerError.localizedDescription.UTF8String
                            : "video decode failed";
                    }
                } else if (status == AVAssetReaderStatusCompleted) {
                    if (outOfRange) {
                        *outOfRange = true;
                    }
                    if (error) {
                        *error = "end of video stream";
                    }
                } else if (error) {
                    *error = "no video sample available";
                }
                CloseReader();
                return nullptr;
            }
            if (CMSampleBufferGetNumSamples(sample) == 0) {
                CFRelease(sample);
                continue;
            }
            const CMTime ptsTime =
                CMSampleBufferGetPresentationTimeStamp(sample);
            const double pts = CMTimeGetSeconds(ptsTime);
            double duration =
                CMTimeGetSeconds(CMSampleBufferGetDuration(sample));
            if (!std::isfinite(duration) || duration <= 0.0) {
                duration = 1.0 / _fps;
            }
            const int64_t sampleFrame =
                int64_t(std::llround(pts * _fps));
            if (!std::isfinite(pts) || sampleFrame < requestedFrame) {
                CFRelease(sample);
                continue;
            }
            CVPixelBufferRef pixelBuffer =
                CMSampleBufferGetImageBuffer(sample);
            if (pixelBuffer) {
                CVPixelBufferRetain(pixelBuffer);
            }
            CFRelease(sample);
            if (!pixelBuffer) {
                if (error) {
                    *error = "video sample had no image buffer";
                }
                return nullptr;
            }
            _lastDecodedFrame = sampleFrame;
            return BuildFrame(
                pixelBuffer, sampleFrame, pts, duration, zeroCopy, error);
        }
    }

    // -----------------------------------------------------------------------
    // Readiness/cache helpers
    // -----------------------------------------------------------------------

    std::shared_ptr<DecodedFrame> FindCachedFrameLocked(
        double target,
        bool wantZeroCopy) const
    {
        const int64_t wanted = FrameIndexForTarget(target);
        if (wanted < 0) {
            return nullptr;
        }
        std::shared_ptr<DecodedFrame> mismatch;
        for (auto it = _cache.rbegin(); it != _cache.rend(); ++it) {
            const std::shared_ptr<DecodedFrame> &frame = *it;
            if (!frame || frame->frameIndex != wanted) {
                continue;
            }
            if (frame->zeroCopy == wantZeroCopy) {
                return frame;
            }
            if (wantZeroCopy && _options.allowCPUFallback && !mismatch) {
                mismatch = frame;
            }
        }
        return mismatch;
    }

    Readiness MakeReadyLocked(const DecodedFrame &frame) const
    {
        Readiness r;
        r.state = ReadinessState::Ready;
        r.frameTime = frame.pts;
        r.validRange = frame.ValidRange();
        r.generation = frame.generation;
        return r;
    }

    Readiness ComputeReadinessLocked(
        double targetTime,
        const MediaRange &acceptableRange) const
    {
        Readiness r;
        if (!_open) {
            r.state = ReadinessState::Failed;
            r.reason = _lastError.empty()
                ? "video source is not open" : _lastError;
            return r;
        }
        if (!std::isfinite(targetTime) || targetTime < 0.0 ||
            FrameIndexForTarget(targetTime) >= _totalFrames) {
            r.state = ReadinessState::Unavailable;
            r.reason = "target time outside video duration";
            return r;
        }

        const std::shared_ptr<DecodedFrame> frame =
            FindCachedFrameLocked(targetTime, _options.preferZeroCopy);
        if (frame) {
            const MediaRange range = frame->ValidRange();
            if (range.Contains(targetTime, 1e-6) &&
                acceptableRange.Contains(frame->pts, 1e-9)) {
                return MakeReadyLocked(*frame);
            }
        }

        if (_lastDecodeFailed && _hasFailedTarget &&
            std::fabs(_lastFailedTarget - targetTime) <=
                std::max(0.5 / _fps, 1e-6)) {
            r.state = _lastOutOfRange
                ? ReadinessState::Unavailable
                : ReadinessState::Failed;
            r.reason = _lastError;
            return r;
        }

        const double halfFrame = 0.5 / _fps;
        bool pending = _decoding &&
            std::fabs(_decodingTarget - targetTime) <= halfFrame;
        for (const PendingRequest &req : _pending) {
            if (std::fabs(req.target - targetTime) <= halfFrame) {
                pending = true;
                break;
            }
        }
        if (pending) {
            r.state = ReadinessState::Pending;
            r.estimatedReadyInSeconds = std::max(
                0.001, _hints.latency.typicalSeconds);
            r.reason = "decoding video frame";
            if (!_cache.empty()) {
                r.hasPreviousFrame = true;
            }
            return r;
        }

        r.state = ReadinessState::Idle;
        r.reason = "video frame not prefetched";
        if (!_cache.empty()) {
            r.hasPreviousFrame = true;
        }
        return r;
    }

    Readiness ComputeReadiness(
        double targetTime,
        const MediaRange &acceptableRange) const
    {
        std::lock_guard<std::mutex> lock(_mutex);
        return ComputeReadinessLocked(targetTime, acceptableRange);
    }

    void NotifyCallbacks(const Readiness &readiness)
    {
        std::vector<ReadinessCallback> callbacks;
        {
            std::lock_guard<std::mutex> lock(_mutex);
            callbacks.reserve(_callbacks.size());
            for (const auto &entry : _callbacks) {
                callbacks.push_back(entry.second);
            }
        }
        for (const ReadinessCallback &callback : callbacks) {
            if (callback) {
                callback(readiness);
            }
        }
    }

    // -----------------------------------------------------------------------
    // Worker loop
    // -----------------------------------------------------------------------

    void WorkerLoop()
    {
        while (true) {
            PendingRequest request;
            bool haveRequest = false;
            {
                std::unique_lock<std::mutex> lock(_mutex);
                _cv.wait(lock, [this]() {
                    return _stop || !_pending.empty();
                });
                if (_stop) {
                    break;
                }
                if (_pending.empty()) {
                    continue;
                }
                // Highest urgency first; among equal urgency take the first
                // queued (current RenderCritical before lookahead Preroll).
                std::size_t best = 0;
                for (std::size_t i = 1; i < _pending.size(); ++i) {
                    if (int(_pending[i].urgency) >
                        int(_pending[best].urgency)) {
                        best = i;
                    }
                }
                request = _pending[best];
                _pending.erase(_pending.begin() + best);
                _decoding = true;
                _decodingTarget = request.target;
                _decodingEpoch = request.epoch;
                haveRequest = true;
            }
            if (!haveRequest) {
                continue;
            }

            // Cache hit: publish without touching the decoder.
            bool cacheHit = false;
            Readiness cacheHitReadiness;
            {
                std::lock_guard<std::mutex> lock(_mutex);
                if (!_stop && request.epoch == _epoch.load()) {
                    const std::shared_ptr<DecodedFrame> cached =
                        FindCachedFrameLocked(
                            request.target, _options.preferZeroCopy);
                    if (cached) {
                        _decoding = false;
                        _lastDecodeFailed = false;
                        _hasFailedTarget = false;
                        cacheHitReadiness = MakeReadyLocked(*cached);
                        cacheHit = true;
                    }
                }
            }
            if (cacheHit) {
                UpdateStats([](FileVideoStats &stats) {
                    ++stats.framesReused;
                });
                NotifyCallbacks(cacheHitReadiness);
                continue;
            }

            if (_options.decodeDelaySeconds > 0.0) {
                std::this_thread::sleep_for(
                    std::chrono::duration<double>(
                        _options.decodeDelaySeconds));
            }
            const auto start = std::chrono::steady_clock::now();
            std::string error;
            bool outOfRange = false;
            std::shared_ptr<DecodedFrame> frame = DecodeFrameAt(
                request.target, _options.preferZeroCopy, request.epoch,
                &error, &outOfRange);
            bool usedCPUFallback = false;
            if (!frame && _options.preferZeroCopy &&
                _options.allowCPUFallback && !outOfRange &&
                _epoch.load(std::memory_order_acquire) == request.epoch &&
                error != "decode cancelled by flush") {
                error.clear();
                outOfRange = false;
                frame = DecodeFrameAt(
                    request.target, /* zeroCopy = */ false, request.epoch,
                    &error, &outOfRange);
                usedCPUFallback = bool(frame);
            }
            const double elapsedSeconds =
                std::chrono::duration<double>(
                    std::chrono::steady_clock::now() - start).count();

            bool publish = false;
            bool isCacheHit = false;
            Readiness readiness;
            {
                std::lock_guard<std::mutex> lock(_mutex);
                _decoding = false;
                const bool stale =
                    _stop || request.epoch != _epoch.load();
                if (!stale && frame) {
                    std::shared_ptr<DecodedFrame> existing;
                    for (auto it = _cache.rbegin(); it != _cache.rend(); ++it) {
                        if (*it && (*it)->frameIndex == frame->frameIndex &&
                            (*it)->zeroCopy == frame->zeroCopy) {
                            existing = *it;
                            break;
                        }
                    }
                    if (existing) {
                        frame = existing;
                        isCacheHit = true;
                    } else {
                        frame->generation = ++_nextGeneration;
                        _cache.push_back(frame);
                        while (_cache.size() > _cacheLimit) {
                            _cache.pop_front();
                        }
                    }
                    _lastDecodeFailed = false;
                    _lastOutOfRange = false;
                    _hasFailedTarget = false;
                    _lastError.clear();
                    readiness = MakeReadyLocked(*frame);
                    publish = true;
                } else if (!stale) {
                    _lastDecodeFailed = !outOfRange;
                    _lastOutOfRange = outOfRange;
                    _lastFailedTarget = request.target;
                    _hasFailedTarget = true;
                    _lastError = error.empty()
                        ? "video decode produced no frame" : error;
                    readiness.state = outOfRange
                        ? ReadinessState::Unavailable
                        : ReadinessState::Failed;
                    readiness.reason = _lastError;
                    publish = true;
                }
            }

            if (!publish) {
                continue;
            }
            UpdateStats([&](FileVideoStats &stats) {
                if (frame) {
                    if (isCacheHit) {
                        ++stats.framesReused;
                    } else {
                        ++stats.framesDecoded;
                    }
                    stats.lastDecodeSeconds = elapsedSeconds;
                    stats.maxDecodeSeconds =
                        std::max(stats.maxDecodeSeconds, elapsedSeconds);
                    if (usedCPUFallback) {
                        ++stats.cpuFallbackFrames;
                    }
                } else if (!outOfRange) {
                    ++stats.decodeFailures;
                }
            });
            NotifyCallbacks(readiness);
        }
    }
};

// ===========================================================================
// FileVideoSource public API
// ===========================================================================

FileVideoSource::FileVideoSource(
    SourceKey key,
    std::string filePath,
    FileVideoOptions options)
  : _impl(std::make_unique<Impl>(
        std::move(key), std::move(filePath), options))
{
    if (_impl->Open()) {
        _impl->StartWorker();
    }
}

FileVideoSource::~FileVideoSource() = default;

SourceKey FileVideoSource::GetKey() const
{
    return _impl->_key;
}

SourceCapabilities FileVideoSource::GetCapabilities() const
{
    return _impl->_capabilities;
}

TimingHints FileVideoSource::GetTimingHints() const
{
    return _impl->_hints;
}

Readiness FileVideoSource::GetReadiness(
    double targetTime,
    const MediaRange &acceptableRange) const
{
    return _impl->ComputeReadiness(targetTime, acceptableRange);
}

void FileVideoSource::Prefetch(const AcquireRequest &request)
{
    _impl->UpdateStats([](FileVideoStats &stats) {
        ++stats.prefetchRequests;
    });
    if (!_impl->_open) {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(_impl->_mutex);
        const uint64_t epoch = _impl->_epoch.load(std::memory_order_relaxed);
        if (std::fabs(request.targetTime) < 1000000.0) {
            if (_impl->FindCachedFrameLocked(
                    request.targetTime, _impl->_options.preferZeroCopy)) {
                _impl->UpdateStats([](FileVideoStats &stats) {
                    ++stats.prefetchCoalesced;
                });
                return;
            }
        }
        const double halfFrame = 0.5 / _impl->_fps;
        for (const Impl::PendingRequest &pending : _impl->_pending) {
            if (std::fabs(pending.target - request.targetTime) <= halfFrame) {
                _impl->UpdateStats([](FileVideoStats &stats) {
                    ++stats.prefetchCoalesced;
                });
                return;
            }
        }
        if (_impl->_decoding &&
            _impl->_decodingEpoch == epoch &&
            std::fabs(_impl->_decodingTarget - request.targetTime) <=
                halfFrame) {
            _impl->UpdateStats([](FileVideoStats &stats) {
                ++stats.prefetchCoalesced;
            });
            return;
        }
        // Keep a small bounded queue; drop lowest-urgency entries first.
        while (_impl->_pending.size() >= 4u) {
            std::size_t drop = 0;
            for (std::size_t i = 1; i < _impl->_pending.size(); ++i) {
                if (int(_impl->_pending[i].urgency) <
                    int(_impl->_pending[drop].urgency)) {
                    drop = i;
                }
            }
            if (int(_impl->_pending[drop].urgency) >
                int(request.urgency)) {
                _impl->UpdateStats([](FileVideoStats &stats) {
                    ++stats.prefetchCoalesced;
                });
                return;
            }
            _impl->_pending.erase(_impl->_pending.begin() + drop);
        }
        Impl::PendingRequest pending;
        pending.target = request.targetTime;
        pending.urgency = request.urgency;
        pending.epoch = epoch;
        _impl->_pending.push_back(pending);
    }
    _impl->_cv.notify_one();
}

Readiness FileVideoSource::TryAcquire(
    const AcquireRequest &request,
    FrameLease *outLease)
{
    Readiness readiness;
    std::shared_ptr<Impl::DecodedFrame> frame;
    {
        std::lock_guard<std::mutex> lock(_impl->_mutex);
        readiness = _impl->ComputeReadinessLocked(
            request.targetTime, request.acceptableRange);
        if (readiness.state != ReadinessState::Ready) {
            return readiness;
        }
        frame = _impl->FindCachedFrameLocked(
            request.targetTime, _impl->_options.preferZeroCopy);
        if (!frame) {
            readiness.state = ReadinessState::Idle;
            readiness.reason = "video frame disappeared from cache";
            return readiness;
        }
    }

    if (!outLease) {
        return readiness;
    }

    FrameLease lease;
    lease.sourceKey = _impl->_key;
    lease.frameTime = frame->pts;
    lease.validRange = frame->ValidRange();
    lease.generation = frame->generation;

    PlanePayload plane;
    plane.descriptor.role = PlaneRole::Color;
    plane.descriptor.dimensions = GfVec2i(frame->width, frame->height);
    if (frame->zeroCopy) {
        plane.descriptor.planeCount = 2;
        plane.descriptor.format.layout = PlaneLayout::YCbCrY;
        plane.descriptor.format.dataType = PlaneDataType::UNorm8;
        plane.descriptor.format.channelCount = 3;
        plane.descriptor.format.bitDepth = 8;
        plane.descriptor.format.colorSpace = ColorSpace::Rec709;
        plane.descriptor.format.ycbcrMatrix = YCbCrMatrix::BT709;
        plane.descriptor.format.ycbcrRange = YCbCrRange::Limited;
        plane.descriptor.format.origin = TextureOrigin::TopLeft;
        plane.descriptor.format.encodingName = TfToken(
            frame->chroma420 ? "420v" :
            (frame->pixelFormat ==
                    kCVPixelFormatType_422YpCbCr8BiPlanarVideoRange
                ? "422v" : "CVPixelBuffer"));

        GpuTexturePayload gpu;
        gpu.backend = GpuBackend::Metal;
        gpu.handleType = TfToken("CVPixelBuffer");
        gpu.handles.push_back(
            reinterpret_cast<uint64_t>(frame->pixelBuffer));
        gpu.owner = std::static_pointer_cast<const void>(frame);
        gpu.zeroCopy = true;
        plane.data = std::move(gpu);
        plane.completion.kind = CompletionKind::Immediate;
        plane.completion.backend = GpuBackend::Metal;
    } else {
        plane.descriptor.planeCount = 1;
        plane.descriptor.format.layout = PlaneLayout::FourChannel;
        plane.descriptor.format.dataType = PlaneDataType::UNorm8;
        plane.descriptor.format.channelCount = 4;
        plane.descriptor.format.bitDepth = 8;
        plane.descriptor.format.colorSpace = ColorSpace::sRGB;
        plane.descriptor.format.origin = TextureOrigin::TopLeft;

        CpuTexturePayload cpu;
        cpu.owner = frame->cpuPixels;
        cpu.data = frame->cpuPixels ? frame->cpuPixels->data() : nullptr;
        cpu.byteSize = frame->cpuPixels ? frame->cpuPixels->size() : 0;
        cpu.rowStrideBytes = size_t(frame->width) * 4u;
        cpu.sliceStrideBytes = cpu.byteSize;
        plane.data = std::move(cpu);
        plane.completion.kind = CompletionKind::Immediate;
        plane.completion.backend = GpuBackend::Unknown;
    }
    lease.planes.push_back(std::move(plane));
    lease.releaseToken =
        std::make_shared<Impl::LeaseToken>(frame, _impl->_sharedStats);

    _impl->UpdateStats([](FileVideoStats &stats) {
        ++stats.leasesCreated;
        ++stats.activeLeases;
    });

    *outLease = std::move(lease);
    return readiness;
}

SubscriptionId FileVideoSource::Subscribe(ReadinessCallback callback)
{
    std::lock_guard<std::mutex> lock(_impl->_mutex);
    const SubscriptionId id = ++_impl->_nextSubscription;
    _impl->_callbacks.emplace_back(id, std::move(callback));
    return id;
}

void FileVideoSource::Unsubscribe(SubscriptionId subscriptionId)
{
    std::lock_guard<std::mutex> lock(_impl->_mutex);
    auto it = std::remove_if(
        _impl->_callbacks.begin(), _impl->_callbacks.end(),
        [subscriptionId](
            const std::pair<SubscriptionId, ReadinessCallback> &entry) {
            return entry.first == subscriptionId;
        });
    _impl->_callbacks.erase(it, _impl->_callbacks.end());
}

void FileVideoSource::Flush(double /* newestTargetHint */)
{
    {
        std::lock_guard<std::mutex> lock(_impl->_mutex);
        _impl->_pending.clear();
        _impl->_epoch.fetch_add(1, std::memory_order_acq_rel);
        _impl->UpdateStats([](FileVideoStats &stats) {
            ++stats.flushes;
        });
    }
    _impl->_cv.notify_all();
}

double FileVideoSource::GetDurationSeconds() const
{
    return _impl->_duration;
}

double FileVideoSource::GetFrameRate() const
{
    return _impl->_fps;
}

GfVec2i FileVideoSource::GetNativeDimensions() const
{
    return GfVec2i(_impl->_width, _impl->_height);
}

bool FileVideoSource::IsOpen() const
{
    return _impl->_open;
}

bool FileVideoSource::IsZeroCopyEnabled() const
{
    return _impl->_options.preferZeroCopy;
}

std::string FileVideoSource::GetFilePath() const
{
    return _impl->_filePath;
}

std::string FileVideoSource::GetLastError() const
{
    std::lock_guard<std::mutex> lock(_impl->_mutex);
    return _impl->_lastError;
}

FileVideoStats FileVideoSource::GetStats() const
{
    std::lock_guard<std::mutex> lock(_impl->_sharedStats->mutex);
    return _impl->_sharedStats->stats;
}

bool FileVideoSource::WaitForTargetReady(
    double targetTime,
    double timeoutSeconds)
{
    if (!_impl->_open) {
        return false;
    }
    const double halfFrame = 0.5 / _impl->_fps;
    MediaRange range;
    range.start = targetTime - halfFrame;
    range.end = targetTime + halfFrame;

    AcquireRequest request;
    request.targetTime = targetTime;
    request.acceptableRange = range;
    request.timeSelection = TimeSelection::NearestWithinTolerance;
    request.planeMask = PlaneMaskFromRole(PlaneRole::Color);
    Prefetch(request);

    const auto deadline = std::chrono::steady_clock::now() +
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(std::max(0.0, timeoutSeconds)));
    while (std::chrono::steady_clock::now() <= deadline) {
        const Readiness r = GetReadiness(targetTime, range);
        if (r.state == ReadinessState::Ready) {
            return true;
        }
        if (r.state == ReadinessState::Failed) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

bool FileVideoSource::HasVideoFileExtension(const std::string &path)
{
    const std::string::size_type slash = path.find_last_of("/\\");
    const std::string::size_type dot = path.find_last_of('.');
    if (dot == std::string::npos ||
        (slash != std::string::npos && dot < slash)) {
        return false;
    }
    const std::string ext = Lower(path.substr(dot + 1));
    return ext == "mov" || ext == "mp4" || ext == "m4v" || ext == "qt";
}

// ===========================================================================
// Provider
// ===========================================================================

bool FileVideoProvider::CanResolve(const SourceOpenRequest &request) const
{
    const std::string provider = Lower(request.key.provider);
    if (provider == FileVideoProviderNames::FileVideo ||
        provider == FileVideoProviderNames::Video) {
        return true;
    }
    if (provider.empty() || provider == FileVideoProviderNames::File) {
        const std::string path = ResourcePathFromRequest(request);
        return FileVideoSource::HasVideoFileExtension(path);
    }
    return false;
}

std::shared_ptr<DynamicTextureSource> FileVideoProvider::OpenSource(
    const SourceOpenRequest &request,
    Diagnostic *diagnostic)
{
    if (diagnostic) {
        *diagnostic = Diagnostic();
    }
    const std::string path = ResourcePathFromRequest(request);
    if (path.empty()) {
        if (diagnostic) {
            diagnostic->code = DiagnosticCodes::SourceOpenFailed;
            diagnostic->message = "file-video source has no file path";
        }
        return nullptr;
    }

    FileVideoOptions options;
    std::string backend;
    if (GetStringParam(request, "backend", &backend)) {
        const std::string lowerBackend = Lower(backend);
        if (lowerBackend == "cpu" || lowerBackend == "software" ||
            lowerBackend == "rgba") {
            options.preferZeroCopy = false;
        } else if (lowerBackend == "metal" || lowerBackend == "gpu" ||
                   lowerBackend == "zerocopy" ||
                   lowerBackend == "zero-copy") {
            options.preferZeroCopy = true;
        }
    }
    if (request.preferredBackend == GpuBackend::OpenGL) {
        options.preferZeroCopy = false;
    }
    bool boolValue = false;
    if (GetBoolParam(request, "zeroCopy", &boolValue)) {
        options.preferZeroCopy = boolValue;
    }
    if (GetBoolParam(request, "cpuFallback", &boolValue)) {
        options.allowCPUFallback = boolValue;
    }
    uint32_t uintValue = options.cacheFrames;
    if (GetUIntParam(request, "cacheFrames", &uintValue) &&
        uintValue > 0) {
        options.cacheFrames = std::min<uint32_t>(uintValue, 64u);
    }
    if (GetUIntParam(request, "decodeDelayMs", &uintValue) &&
        uintValue > 0) {
        options.decodeDelaySeconds =
            double(std::min<uint32_t>(uintValue, 5000u)) / 1000.0;
    }

    auto source = std::make_shared<FileVideoSource>(
        request.key, path, options);
    if (!source->IsOpen()) {
        if (diagnostic) {
            diagnostic->code = DiagnosticCodes::SourceOpenFailed;
            diagnostic->message = source->GetLastError();
        }
        return nullptr;
    }
    return source;
}

void RegisterFileVideoProvider(DynamicTextureRegistry &registry)
{
    registry.RegisterProvider(std::make_shared<FileVideoProvider>());
}

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE
