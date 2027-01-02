//
// Copyright 2026
//
// FFmpeg/libavformat/libavcodec-backed file-video provider. Decode runs on a
// per-source background worker and exposes CPU RGBA payloads through the same
// contract scheduler semantics as the AVFoundation provider. No process-global
// playback/time registry: each source owns its demux/decode session and cache.
#include "usdDynamicTextures/FFmpegVideoProvider.h"

extern "C" {
// FFmpeg 8 public headers are not wrapped in extern "C" themselves.
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

#include "pxr/base/arch/fileSystem.h"
#include "pxr/base/gf/vec2i.h"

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

std::string AvErrorString(int code)
{
    char buffer[AV_ERROR_MAX_STRING_SIZE] = {};
    if (av_strerror(code, buffer, sizeof(buffer)) < 0) {
        std::snprintf(buffer, sizeof(buffer), "FFmpeg error %d", code);
    }
    return std::string(buffer);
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
            "ffmpeg-video://", "ffmpeg://", "file://"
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

int64_t FrameIndexForTarget(double target, double fps)
{
    if (!std::isfinite(target) || target < 0.0 || !std::isfinite(fps) ||
        fps <= 0.0) {
        return -1;
    }
    const double raw = std::floor(target * fps + kFrameEps);
    if (raw < 0.0) {
        return -1;
    }
    if (raw > double(std::numeric_limits<int64_t>::max() / 2)) {
        return std::numeric_limits<int64_t>::max() / 2;
    }
    return static_cast<int64_t>(raw);
}

} // namespace

// ===========================================================================
// Impl: FFmpeg decode worker, cache, readiness, leases
// ===========================================================================

struct FFmpegVideoSource::Impl
{
    struct SharedStats
    {
        mutable std::mutex mutex;
        FFmpegVideoStats stats;
    };

    struct DecodedFrame
    {
        uint64_t generation = 0;
        int64_t frameIndex = -1;
        double pts = 0.0;
        double duration = 0.0;
        int width = 0;
        int height = 0;
        std::shared_ptr<std::vector<uint8_t>> cpuPixels;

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
        FFmpegVideoOptions options)
      : _key(std::move(key))
      , _filePath(std::move(filePath))
      , _options(options)
    {
        _options.cacheFrames = std::max<uint32_t>(1, _options.cacheFrames);
        _cacheLimit = _options.cacheFrames;
        _requestedZeroCopy = _options.requestedZeroCopy;
        _sharedStats = std::make_shared<SharedStats>();
    }

    ~Impl()
    {
        Shutdown();
        FreeFFmpeg();
    }

    SourceKey _key;
    std::string _filePath;
    FFmpegVideoOptions _options;
    uint32_t _cacheLimit = 4;

    bool _open = false;
    double _duration = 0.0;
    double _fps = 24.0;
    int _width = 0;
    int _height = 0;
    int _totalFrames = 0;
    bool _requestedZeroCopy = false;
    SourceCapabilities _capabilities;
    TimingHints _hints;

    // FFmpeg decode session. Opened once in Open(); worker-only after that.
    AVFormatContext *_fmtCtx = nullptr;
    AVCodecContext *_codecCtx = nullptr;
    AVStream *_stream = nullptr;
    AVPacket *_packet = nullptr;
    AVFrame *_frame = nullptr;
    SwsContext *_sws = nullptr;
    int _videoStreamIndex = -1;
    AVRational _streamTimeBase{ 1, 24 };
    double _startTimeSeconds = 0.0;
    bool _decoderReady = false;
    uint64_t _decoderEpoch = 0;
    bool _demuxEof = false;

    mutable std::mutex _mutex;
    std::condition_variable _cv;
    std::thread _worker;
    bool _stop = false;
    bool _workerStarted = false;

    std::vector<PendingRequest> _pending;
    bool _decoding = false;
    double _decodingTarget = 0.0;
    uint64_t _decodingEpoch = 0;
    std::atomic<uint64_t> _epoch{ 0 };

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
    // Open / FFmpeg resource management
    // -----------------------------------------------------------------------

    void FreeFFmpeg()
    {
        if (_sws) {
            sws_freeContext(_sws);
            _sws = nullptr;
        }
        if (_frame) {
            av_frame_free(&_frame);
        }
        if (_packet) {
            av_packet_free(&_packet);
        }
        if (_codecCtx) {
            avcodec_free_context(&_codecCtx);
        }
        if (_fmtCtx) {
            avformat_close_input(&_fmtCtx);
        }
        _stream = nullptr;
        _videoStreamIndex = -1;
        _decoderReady = false;
    }

    void ResetDecoderState()
    {
        if (_codecCtx) {
            avcodec_flush_buffers(_codecCtx);
        }
        if (_frame) {
            av_frame_unref(_frame);
        }
        _demuxEof = false;
    }

    bool Open()
    {
        if (_filePath.empty()) {
            _lastError = "empty ffmpeg-video path";
            return false;
        }
        if (ArchFileAccess(_filePath.c_str(), R_OK) != 0) {
            _lastError = "video file not found or unreadable: " + _filePath;
            return false;
        }

        int ret = avformat_open_input(&_fmtCtx, _filePath.c_str(), nullptr, nullptr);
        if (ret < 0) {
            _lastError = "ffmpeg failed to open '" + _filePath + "': " +
                AvErrorString(ret);
            FreeFFmpeg();
            return false;
        }
        ret = avformat_find_stream_info(_fmtCtx, nullptr);
        if (ret < 0) {
            _lastError = "ffmpeg failed to inspect streams: " +
                AvErrorString(ret);
            FreeFFmpeg();
            return false;
        }

        const AVCodec *decoder = nullptr;
        _videoStreamIndex = av_find_best_stream(
            _fmtCtx, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
        if (_videoStreamIndex < 0 || !decoder) {
            _lastError = "no decodable video track in: " + _filePath;
            FreeFFmpeg();
            return false;
        }
        _stream = _fmtCtx->streams[_videoStreamIndex];
        _streamTimeBase = _stream->time_base;
        if (_streamTimeBase.num <= 0 || _streamTimeBase.den <= 0) {
            _streamTimeBase = AVRational{ 1, 24 };
        }

        _codecCtx = avcodec_alloc_context3(decoder);
        if (!_codecCtx) {
            _lastError = "ffmpeg failed to allocate decoder context";
            FreeFFmpeg();
            return false;
        }
        ret = avcodec_parameters_to_context(
            _codecCtx, _stream->codecpar);
        if (ret < 0) {
            _lastError = "ffmpeg failed to copy stream parameters: " +
                AvErrorString(ret);
            FreeFFmpeg();
            return false;
        }
        // Keep decoding deterministic and lightweight for per-source workers.
        _codecCtx->thread_count = 1;
        ret = avcodec_open2(_codecCtx, decoder, nullptr);
        if (ret < 0) {
            _lastError = "ffmpeg failed to open video decoder: " +
                AvErrorString(ret);
            FreeFFmpeg();
            return false;
        }

        _packet = av_packet_alloc();
        _frame = av_frame_alloc();
        if (!_packet || !_frame) {
            _lastError = "ffmpeg failed to allocate packet/frame";
            FreeFFmpeg();
            return false;
        }

        const double nominalFps =
            av_q2d(av_guess_frame_rate(_fmtCtx, _stream, nullptr));
        double fps = nominalFps;
        if (!std::isfinite(fps) || fps <= 0.0) {
            fps = av_q2d(_stream->avg_frame_rate);
        }
        if (!std::isfinite(fps) || fps <= 0.0) {
            fps = av_q2d(_stream->r_frame_rate);
        }
        _fps = (std::isfinite(fps) && fps > 0.0) ? fps : 24.0;

        double duration = 0.0;
        if (_fmtCtx->duration != AV_NOPTS_VALUE && _fmtCtx->duration > 0) {
            duration = double(_fmtCtx->duration) / double(AV_TIME_BASE);
        }
        if ((!std::isfinite(duration) || duration <= 0.0) &&
            _stream->duration != AV_NOPTS_VALUE && _stream->duration > 0) {
            duration = double(_stream->duration) * av_q2d(_streamTimeBase);
        }
        if (!std::isfinite(duration) || duration <= 0.0) {
            _lastError = "video has invalid duration: " + _filePath;
            FreeFFmpeg();
            return false;
        }
        _duration = duration;

        _width = _codecCtx->width;
        _height = _codecCtx->height;
        if (_width <= 0 || _height <= 0) {
            _lastError = "video has invalid dimensions: " + _filePath;
            FreeFFmpeg();
            return false;
        }
        _totalFrames = std::max<int>(
            1, int(std::llround(_duration * _fps)));

        _startTimeSeconds =
            (_stream->start_time != AV_NOPTS_VALUE)
                ? double(_stream->start_time) * av_q2d(_streamTimeBase)
                : 0.0;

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
        color.planeCount = 1;
        color.format.layout = PlaneLayout::FourChannel;
        color.format.dataType = PlaneDataType::UNorm8;
        color.format.channelCount = 4;
        color.format.bitDepth = 8;
        color.format.colorSpace = ColorSpace::sRGB;
        color.format.origin = TextureOrigin::TopLeft;
        _capabilities.planeDescriptors.push_back(color);
        _capabilities.supportedBackends = {
            GpuBackend::OpenGL, GpuBackend::Hgi, GpuBackend::Metal
        };

        ProxyLevel proxy;
        proxy.level = 0;
        proxy.width = uint32_t(_width);
        proxy.height = uint32_t(_height);
        proxy.estimatedByteSize =
            size_t(_width) * size_t(_height) * 4u;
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
            size_t(_width) * size_t(_height) * size_t(_cacheLimit) * 4u;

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
        {
            std::lock_guard<std::mutex> lock(_sharedStats->mutex);
            _sharedStats->stats.activeLeases = 0;
        }
    }

    void UpdateStats(const std::function<void(FFmpegVideoStats &)> &fn)
    {
        std::lock_guard<std::mutex> lock(_sharedStats->mutex);
        fn(_sharedStats->stats);
    }

    int64_t FrameIndexFor(double target) const
    {
        return FrameIndexForTarget(target, _fps);
    }

    // -----------------------------------------------------------------------
    // Worker-only decode session
    // -----------------------------------------------------------------------

    bool SeekToFrame(int64_t requestedFrame, uint64_t epoch, std::string *error)
    {
        if (!_fmtCtx || !_codecCtx || !_stream) {
            if (error) {
                *error = "ffmpeg decoder is not open";
            }
            return false;
        }
        const double seconds = std::max(0.0, double(requestedFrame) / _fps);
        const int64_t targetTs = av_rescale_q(
            int64_t(std::llround((seconds + _startTimeSeconds) * AV_TIME_BASE)),
            AV_TIME_BASE_Q, _streamTimeBase);
        const int ret = av_seek_frame(
            _fmtCtx, _videoStreamIndex, targetTs, AVSEEK_FLAG_BACKWARD);
        if (ret < 0) {
            if (error) {
                *error = "ffmpeg seek failed: " + AvErrorString(ret);
            }
            _decoderReady = false;
            return false;
        }
        ResetDecoderState();
        _decoderReady = true;
        _decoderEpoch = epoch;
        _lastDecodedFrame = -1;
        return true;
    }

    int64_t _lastDecodedFrame = -1;

    std::shared_ptr<DecodedFrame> BuildFrame(
        AVFrame *avFrame,
        int64_t sampleFrame,
        double pts,
        double duration,
        std::string *error)
    {
        if (!avFrame || avFrame->width <= 0 || avFrame->height <= 0) {
            if (error) {
                *error = "decoded frame has invalid dimensions";
            }
            return nullptr;
        }
        const int width = avFrame->width;
        const int height = avFrame->height;

        _sws = sws_getCachedContext(
            _sws,
            width, height, AVPixelFormat(avFrame->format),
            width, height, AV_PIX_FMT_RGBA,
            SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!_sws) {
            if (error) {
                *error = "failed to create FFmpeg RGBA scale context";
            }
            return nullptr;
        }

        auto rgba = std::make_shared<std::vector<uint8_t>>(
            size_t(width) * size_t(height) * 4u);
        uint8_t *dstData[4] = { rgba->data(), nullptr, nullptr, nullptr };
        int dstLinesize[4] = { width * 4, 0, 0, 0 };
        const int rows = sws_scale(
            _sws,
            avFrame->data, avFrame->linesize,
            0, height,
            dstData, dstLinesize);
        if (rows != height) {
            if (error) {
                *error = "FFmpeg RGBA conversion failed";
            }
            return nullptr;
        }

        auto frame = std::make_shared<DecodedFrame>();
        frame->frameIndex = sampleFrame;
        frame->pts = pts;
        frame->duration = duration;
        frame->width = width;
        frame->height = height;
        frame->cpuPixels = std::move(rgba);
        return frame;
    }

    std::shared_ptr<DecodedFrame> DecodeFrameAt(
        double targetSeconds,
        uint64_t epoch,
        std::string *error,
        bool *outOfRange)
    {
        if (outOfRange) {
            *outOfRange = false;
        }
        const int64_t requestedFrame = FrameIndexFor(targetSeconds);
        if (requestedFrame < 0 || requestedFrame >= _totalFrames) {
            if (outOfRange) {
                *outOfRange = true;
            }
            if (error) {
                *error = "target time outside video duration";
            }
            return nullptr;
        }

        const bool canReuse =
            _decoderReady && _decoderEpoch == epoch &&
            _lastDecodedFrame >= 0 &&
            requestedFrame > _lastDecodedFrame &&
            (requestedFrame - _lastDecodedFrame) <= kMaxForwardSkipFrames;
        if (!canReuse) {
            if (!SeekToFrame(requestedFrame, epoch, error)) {
                return nullptr;
            }
        }

        const double tb = av_q2d(_streamTimeBase);
        while (true) {
            if (_epoch.load(std::memory_order_acquire) != epoch) {
                if (error) {
                    *error = "decode cancelled by flush";
                }
                _decoderReady = false;
                return nullptr;
            }

            av_frame_unref(_frame);
            int ret = avcodec_receive_frame(_codecCtx, _frame);
            if (ret == 0) {
                const int64_t bestPts =
                    (_frame->best_effort_timestamp != AV_NOPTS_VALUE)
                        ? _frame->best_effort_timestamp
                        : _frame->pts;
                double pts = 0.0;
                if (bestPts != AV_NOPTS_VALUE) {
                    pts = double(bestPts) * tb - _startTimeSeconds;
                } else {
                    pts = double(_lastDecodedFrame + 1) / _fps;
                }
                double duration = 1.0 / _fps;
                if (_frame->duration > 0) {
                    duration = double(_frame->duration) * tb;
                }
                if (!std::isfinite(pts) || !std::isfinite(duration) ||
                    duration <= 0.0) {
                    pts = double(_lastDecodedFrame + 1) / _fps;
                    duration = 1.0 / _fps;
                }
                const int64_t sampleFrame =
                    int64_t(std::llround(pts * _fps));
                if (sampleFrame < requestedFrame) {
                    continue;
                }
                _lastDecodedFrame = sampleFrame;
                return BuildFrame(
                    _frame, sampleFrame, pts, duration, error);
            }
            if (ret == AVERROR_EOF) {
                _decoderReady = false;
                if (outOfRange) {
                    *outOfRange = true;
                }
                if (error) {
                    *error = "end of video stream";
                }
                return nullptr;
            }
            if (ret != AVERROR(EAGAIN)) {
                _decoderReady = false;
                if (error) {
                    *error = "ffmpeg receive_frame failed: " +
                        AvErrorString(ret);
                }
                return nullptr;
            }

            if (_demuxEof) {
                _decoderReady = false;
                if (outOfRange) {
                    *outOfRange = true;
                }
                if (error) {
                    *error = "end of video stream";
                }
                return nullptr;
            }

            while (true) {
                const int readRet = av_read_frame(_fmtCtx, _packet);
                if (readRet == 0) {
                    if (_packet->stream_index == _videoStreamIndex) {
                        const int sendRet =
                            avcodec_send_packet(_codecCtx, _packet);
                        av_packet_unref(_packet);
                        if (sendRet < 0 && sendRet != AVERROR(EAGAIN)) {
                            _decoderReady = false;
                            if (error) {
                                *error = "ffmpeg send_packet failed: " +
                                    AvErrorString(sendRet);
                            }
                            return nullptr;
                        }
                        break;
                    }
                    av_packet_unref(_packet);
                    continue;
                }
                if (readRet == AVERROR_EOF) {
                    _demuxEof = true;
                    avcodec_send_packet(_codecCtx, nullptr);
                    break;
                }
                _decoderReady = false;
                if (error) {
                    *error = "ffmpeg read frame failed: " +
                        AvErrorString(readRet);
                }
                return nullptr;
            }
        }
    }

    // -----------------------------------------------------------------------
    // Readiness/cache helpers
    // -----------------------------------------------------------------------

    std::shared_ptr<DecodedFrame> FindCachedFrameLocked(double target) const
    {
        const int64_t wanted = FrameIndexFor(target);
        if (wanted < 0) {
            return nullptr;
        }
        for (auto it = _cache.rbegin(); it != _cache.rend(); ++it) {
            const std::shared_ptr<DecodedFrame> &frame = *it;
            if (frame && frame->frameIndex == wanted) {
                return frame;
            }
        }
        return nullptr;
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
            FrameIndexFor(targetTime) >= _totalFrames) {
            r.state = ReadinessState::Unavailable;
            r.reason = "target time outside video duration";
            return r;
        }

        const std::shared_ptr<DecodedFrame> frame =
            FindCachedFrameLocked(targetTime);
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

            bool cacheHit = false;
            Readiness cacheHitReadiness;
            {
                std::lock_guard<std::mutex> lock(_mutex);
                if (!_stop && request.epoch == _epoch.load()) {
                    const std::shared_ptr<DecodedFrame> cached =
                        FindCachedFrameLocked(request.target);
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
                UpdateStats([](FFmpegVideoStats &stats) {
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
                request.target, request.epoch, &error, &outOfRange);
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
                        if (*it &&
                            (*it)->frameIndex == frame->frameIndex) {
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
            UpdateStats([&](FFmpegVideoStats &stats) {
                if (frame) {
                    if (isCacheHit) {
                        ++stats.framesReused;
                    } else {
                        ++stats.framesDecoded;
                    }
                    stats.lastDecodeSeconds = elapsedSeconds;
                    stats.maxDecodeSeconds =
                        std::max(stats.maxDecodeSeconds, elapsedSeconds);
                    if (_requestedZeroCopy) {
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
// FFmpegVideoSource public API
// ===========================================================================

FFmpegVideoSource::FFmpegVideoSource(
    SourceKey key,
    std::string filePath,
    FFmpegVideoOptions options)
  : _impl(std::make_unique<Impl>(
        std::move(key), std::move(filePath), options))
{
    if (_impl->Open()) {
        _impl->StartWorker();
    }
}

FFmpegVideoSource::~FFmpegVideoSource() = default;

SourceKey FFmpegVideoSource::GetKey() const
{
    return _impl->_key;
}

SourceCapabilities FFmpegVideoSource::GetCapabilities() const
{
    return _impl->_capabilities;
}

TimingHints FFmpegVideoSource::GetTimingHints() const
{
    return _impl->_hints;
}

Readiness FFmpegVideoSource::GetReadiness(
    double targetTime,
    const MediaRange &acceptableRange) const
{
    return _impl->ComputeReadiness(targetTime, acceptableRange);
}

void FFmpegVideoSource::Prefetch(const AcquireRequest &request)
{
    _impl->UpdateStats([](FFmpegVideoStats &stats) {
        ++stats.prefetchRequests;
    });
    if (!_impl->_open) {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(_impl->_mutex);
        const uint64_t epoch = _impl->_epoch.load(std::memory_order_relaxed);
        if (std::fabs(request.targetTime) < 1000000.0) {
            if (_impl->FindCachedFrameLocked(request.targetTime)) {
                _impl->UpdateStats([](FFmpegVideoStats &stats) {
                    ++stats.prefetchCoalesced;
                });
                return;
            }
        }
        const double halfFrame = 0.5 / _impl->_fps;
        for (const Impl::PendingRequest &pending : _impl->_pending) {
            if (std::fabs(pending.target - request.targetTime) <= halfFrame) {
                _impl->UpdateStats([](FFmpegVideoStats &stats) {
                    ++stats.prefetchCoalesced;
                });
                return;
            }
        }
        if (_impl->_decoding &&
            _impl->_decodingEpoch == epoch &&
            std::fabs(_impl->_decodingTarget - request.targetTime) <=
                halfFrame) {
            _impl->UpdateStats([](FFmpegVideoStats &stats) {
                ++stats.prefetchCoalesced;
            });
            return;
        }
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
                _impl->UpdateStats([](FFmpegVideoStats &stats) {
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

Readiness FFmpegVideoSource::TryAcquire(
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
        frame = _impl->FindCachedFrameLocked(request.targetTime);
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

    lease.planes.push_back(std::move(plane));
    lease.releaseToken =
        std::make_shared<Impl::LeaseToken>(frame, _impl->_sharedStats);

    _impl->UpdateStats([](FFmpegVideoStats &stats) {
        ++stats.leasesCreated;
        ++stats.activeLeases;
    });

    *outLease = std::move(lease);
    return readiness;
}

SubscriptionId FFmpegVideoSource::Subscribe(ReadinessCallback callback)
{
    std::lock_guard<std::mutex> lock(_impl->_mutex);
    const SubscriptionId id = ++_impl->_nextSubscription;
    _impl->_callbacks.emplace_back(id, std::move(callback));
    return id;
}

void FFmpegVideoSource::Unsubscribe(SubscriptionId subscriptionId)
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

void FFmpegVideoSource::Flush(double /* newestTargetHint */)
{
    {
        std::lock_guard<std::mutex> lock(_impl->_mutex);
        _impl->_pending.clear();
        _impl->_epoch.fetch_add(1, std::memory_order_acq_rel);
        _impl->UpdateStats([](FFmpegVideoStats &stats) {
            ++stats.flushes;
        });
    }
    _impl->_cv.notify_all();
}

double FFmpegVideoSource::GetDurationSeconds() const
{
    return _impl->_duration;
}

double FFmpegVideoSource::GetFrameRate() const
{
    return _impl->_fps;
}

GfVec2i FFmpegVideoSource::GetNativeDimensions() const
{
    return GfVec2i(_impl->_width, _impl->_height);
}

bool FFmpegVideoSource::IsOpen() const
{
    return _impl->_open;
}

bool FFmpegVideoSource::IsZeroCopyEnabled() const
{
    return false;
}

std::string FFmpegVideoSource::GetFilePath() const
{
    return _impl->_filePath;
}

std::string FFmpegVideoSource::GetLastError() const
{
    std::lock_guard<std::mutex> lock(_impl->_mutex);
    return _impl->_lastError;
}

FFmpegVideoStats FFmpegVideoSource::GetStats() const
{
    std::lock_guard<std::mutex> lock(_impl->_sharedStats->mutex);
    return _impl->_sharedStats->stats;
}

bool FFmpegVideoSource::WaitForTargetReady(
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

bool FFmpegVideoSource::HasVideoFileExtension(const std::string &path)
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

bool FFmpegVideoProvider::CanResolve(
    const SourceOpenRequest &request) const
{
    const std::string provider = Lower(request.key.provider);
    if (provider == FFmpegVideoProviderNames::FFmpegVideo ||
        provider == FFmpegVideoProviderNames::FFmpeg) {
        return true;
    }
    if (provider.empty() || provider == "file") {
        const std::string path = ResourcePathFromRequest(request);
        return FFmpegVideoSource::HasVideoFileExtension(path);
    }
    return false;
}

std::shared_ptr<DynamicTextureSource> FFmpegVideoProvider::OpenSource(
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
            diagnostic->message = "ffmpeg-video source has no file path";
        }
        return nullptr;
    }

    bool wantZeroCopy = false;
    std::string backend;
    if (GetStringParam(request, "backend", &backend)) {
        const std::string lowerBackend = Lower(backend);
        if (lowerBackend == "metal" || lowerBackend == "gpu" ||
            lowerBackend == "zerocopy" ||
            lowerBackend == "zero-copy") {
            wantZeroCopy = true;
        }
    }
    bool boolValue = false;
    if (GetBoolParam(request, "zeroCopy", &boolValue)) {
        wantZeroCopy = boolValue;
    }
    FFmpegVideoOptions options;
    if (GetBoolParam(request, "cpuFallback", &boolValue)) {
        options.allowCPUFallback = boolValue;
    }
    if (wantZeroCopy && !options.allowCPUFallback) {
        if (diagnostic) {
            diagnostic->code = DiagnosticCodes::UnsupportedBackend;
            diagnostic->message =
                "ffmpeg-video provider only produces CPU RGBA payloads; "
                "enable cpuFallback or use backend=cpu";
        }
        return nullptr;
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

    options.requestedZeroCopy = wantZeroCopy;
    auto source = std::make_shared<FFmpegVideoSource>(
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

void RegisterFFmpegVideoProvider(DynamicTextureRegistry &registry)
{
    registry.RegisterProvider(std::make_shared<FFmpegVideoProvider>());
}

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE
