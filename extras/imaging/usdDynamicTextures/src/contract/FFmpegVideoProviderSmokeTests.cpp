//
// Copyright 2026
//
// FFmpeg file-video provider smoke tests: provider resolution/metadata,
// CPU payload negotiation, scheduler playback/scrub/readiness/fallback/lease
// lifecycle, and per-source isolation alongside the AVFoundation provider.
#include "usdDynamicTextures/FFmpegVideoProvider.h"
#include "usdDynamicTextures/DynamicTextureScheduler.h"

#include "pxr/base/gf/vec2i.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace UsdDynamicTextures;

#ifndef DYNTEX_TEST_MEDIA_DIR
#define DYNTEX_TEST_MEDIA_DIR "testdata"
#endif

namespace {

int g_failures = 0;
int g_checks = 0;

void Expect(bool condition, const char *message)
{
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::fprintf(stderr, "FAIL: %s\n", message);
    }
}

double NowSeconds()
{
    return std::chrono::duration<double>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string MediaPath(const char *name)
{
    return std::string(DYNTEX_TEST_MEDIA_DIR) + "/" + name;
}

SourceOpenRequest MakeOpenRequest(
    const std::string &provider,
    const std::string &resource)
{
    SourceOpenRequest request;
    request.key.provider = provider;
    request.key.resource = resource;
    request.location = resource;
    return request;
}

MediaRange RangeAround(double target, double tolerance)
{
    MediaRange range;
    range.start = target - tolerance;
    range.end = target + tolerance;
    return range;
}

bool AcquireLease(
    FFmpegVideoSource &source,
    double target,
    FrameLease *outLease)
{
    const double tolerance = 0.4 / std::max(1.0, source.GetFrameRate());
    AcquireRequest request;
    request.targetTime = target;
    request.acceptableRange = RangeAround(target, tolerance);
    request.timeSelection = TimeSelection::NearestWithinTolerance;
    request.planeMask = PlaneMaskFromRole(PlaneRole::Color);
    if (!source.WaitForTargetReady(target, 5.0)) {
        return false;
    }
    const Readiness r = source.TryAcquire(request, outLease);
    return r.state == ReadinessState::Ready && outLease->IsValid();
}

void CheckCpuLease(
    const FrameLease &lease,
    uint32_t expectedWidth,
    uint32_t expectedHeight,
    const char *label)
{
    Expect(lease.IsValid(), label);
    const PlanePayload *plane = lease.FindPlane(PlaneRole::Color);
    Expect(plane != nullptr && plane->IsCpu(), label);
    if (!plane) {
        return;
    }
    const CpuTexturePayload *cpu =
        std::get_if<CpuTexturePayload>(&plane->data);
    Expect(cpu && cpu->IsValid() && cpu->owner &&
               cpu->byteSize ==
                   size_t(expectedWidth) * size_t(expectedHeight) * 4u &&
               cpu->rowStrideBytes == size_t(expectedWidth) * 4u,
           "CPU RGBA payload byte layout");
    Expect(plane->descriptor.planeCount == 1 &&
               plane->descriptor.format.layout == PlaneLayout::FourChannel &&
               plane->descriptor.format.dataType == PlaneDataType::UNorm8 &&
               plane->descriptor.format.channelCount == 4 &&
               plane->descriptor.format.bitDepth == 8 &&
               plane->descriptor.format.colorSpace == ColorSpace::sRGB &&
               plane->descriptor.format.origin == TextureOrigin::TopLeft,
           "CPU RGBA plane metadata");
    Expect(plane->completion.IsValid() &&
               plane->completion.kind == CompletionKind::Immediate,
           "CPU lease completion immediate");
}

void TestRegistryResolutionAndMetadata()
{
    const std::string h264Path = MediaPath("file_video_h264.mov");
    const std::string proresPath = MediaPath("file_video_prores.mov");

    auto registry = CreateDynamicTextureRegistry();
    RegisterFFmpegVideoProvider(*registry);

    Diagnostic diag;
    std::shared_ptr<DynamicTextureSource> source =
        registry->ResolveSource(
            MakeOpenRequest("ffmpeg-video", h264Path), &diag);
    Expect(bool(source) && diag.code.empty(),
           "resolve explicit ffmpeg-video source");
    if (source) {
        const SourceCapabilities caps = source->GetCapabilities();
        Expect(caps.kind == SourceKind::FileVideo &&
                   caps.seekable && caps.deterministic &&
                   !caps.realtime && !caps.latestFrameOnly,
               "ffmpeg-video capabilities");
        Expect(std::fabs(caps.nominalFrameRate - 24.0) < 1e-6,
               "ffmpeg-video frame rate");
        Expect(caps.planes == PlaneMaskFromRole(PlaneRole::Color),
               "ffmpeg-video Color plane mask");
        Expect(caps.planeDescriptors.size() == 1 &&
                   caps.planeDescriptors[0].planeCount == 1 &&
                   caps.planeDescriptors[0].dimensions ==
                       GfVec2i(64, 48) &&
                   caps.planeDescriptors[0].format.layout ==
                       PlaneLayout::FourChannel &&
                   caps.planeDescriptors[0].format.dataType ==
                       PlaneDataType::UNorm8 &&
                   caps.planeDescriptors[0].format.channelCount == 4 &&
                   caps.planeDescriptors[0].format.colorSpace ==
                       ColorSpace::sRGB &&
                   caps.planeDescriptors[0].format.origin ==
                       TextureOrigin::TopLeft,
               "FFmpeg CPU RGBA capability descriptor");
        Expect(!caps.supportedBackends.empty(),
               "FFmpeg CPU upload supported backends advertised");
        const TimingHints hints = source->GetTimingHints();
        Expect(hints.latency.IsValid() &&
                   hints.latency.maxSeconds > 0.0 &&
                   hints.seekLatencySeconds > 0.0 &&
                   hints.preroll.frames > 0 &&
                   hints.preferredLookaheadSeconds > 0.0,
               "ffmpeg-video timing hints");

        auto * const ffmpegSource =
            dynamic_cast<FFmpegVideoSource *>(source.get());
        Expect(ffmpegSource != nullptr,
               "resolved source is FFmpegVideoSource");
        if (ffmpegSource) {
            Expect(ffmpegSource->IsOpen() &&
                       std::fabs(
                           ffmpegSource->GetDurationSeconds() - 1.0) <
                           1e-3 &&
                       ffmpegSource->GetNativeDimensions() ==
                           GfVec2i(64, 48) &&
                       !ffmpegSource->IsZeroCopyEnabled(),
                   "ffmpeg-video metadata");
        }
    }

    // Legacy/plain movie path resolution by extension.
    source = registry->ResolveSource(
        MakeOpenRequest("", h264Path), &diag);
    Expect(bool(source) && diag.code.empty(),
           "resolve plain .mov path by extension through FFmpeg provider");

    // file:// URI path resolution.
    source = registry->ResolveSource(
        MakeOpenRequest("", "file://" + h264Path), &diag);
    Expect(bool(source) && diag.code.empty(),
           "resolve file:// legacy video URI through FFmpeg provider");

    // ProRes 10-bit 4:2:2 also converts to CPU RGBA.
    source = registry->ResolveSource(
        MakeOpenRequest("ffmpeg-video", proresPath), &diag);
    Expect(bool(source) && diag.code.empty(),
           "resolve ProRes ffmpeg-video source");
    if (source) {
        auto * const prores =
            dynamic_cast<FFmpegVideoSource *>(source.get());
        Expect(prores &&
                   std::fabs(prores->GetDurationSeconds() - 0.5) < 1e-3 &&
                   std::fabs(prores->GetFrameRate() - 24.0) < 1e-6,
               "ProRes metadata");
        FrameLease lease;
        Expect(prores && AcquireLease(*prores, 2.0 / 24.0, &lease),
               "acquire ProRes CPU frame");
        if (prores && lease.IsValid()) {
            CheckCpuLease(lease, 64, 48, "ProRes CPU lease");
            Expect(std::fabs(lease.frameTime - 2.0 / 24.0) < 0.01,
                   "ProRes frame time");
        }
    }

    // Missing file yields an explicit open diagnostic.
    diag = Diagnostic();
    source = registry->ResolveSource(
        MakeOpenRequest("ffmpeg-video", MediaPath("does_not_exist.mov")),
        &diag);
    Expect(!source && diag.code == DiagnosticCodes::SourceOpenFailed &&
               !diag.message.empty(),
           "missing video produces SourceOpenFailed diagnostic");

    // Corrupt video file with a valid extension fails to open.
    const std::string corruptPath =
        MediaPath("dyntex_ffmpeg_corrupt_test.mov");
    {
        std::ofstream out(corruptPath, std::ios::binary);
        out << "this is not a QuickTime or Matroska movie";
    }
    diag = Diagnostic();
    source = registry->ResolveSource(
        MakeOpenRequest("ffmpeg-video", corruptPath), &diag);
    Expect(!source && diag.code == DiagnosticCodes::SourceOpenFailed &&
               !diag.message.empty(),
           "corrupt video produces SourceOpenFailed diagnostic");
    std::remove(corruptPath.c_str());

    // Unknown extension is not claimed.
    diag = Diagnostic();
    source = registry->ResolveSource(
        MakeOpenRequest("", MediaPath("not_video.png")), &diag);
    Expect(!source && diag.code == DiagnosticCodes::SourceMissing,
           "non-video extension not claimed by FFmpeg provider");

    // Explicit AVFoundation scheme is not claimed by the FFmpeg provider.
    diag = Diagnostic();
    source = registry->ResolveSource(
        MakeOpenRequest("file-video", h264Path), &diag);
    Expect(!source && diag.code == DiagnosticCodes::SourceMissing,
           "explicit file-video scheme not claimed by FFmpeg provider");

    Expect(FFmpegVideoSource::HasVideoFileExtension("CLIP.MP4") &&
               !FFmpegVideoSource::HasVideoFileExtension("albedo.exr"),
           "FFmpeg legacy extension checks");
}

void TestPayloadNegotiation()
{
    const std::string h264Path = MediaPath("file_video_h264.mov");
    auto registry = CreateDynamicTextureRegistry();
    RegisterFFmpegVideoProvider(*registry);

    SourceOpenRequest cpuRequest =
        MakeOpenRequest("ffmpeg-video", h264Path);
    cpuRequest.parameters["backend"] = std::string("cpu");
    Diagnostic diag;
    auto baseSource = registry->ResolveSource(cpuRequest, &diag);
    auto source = std::dynamic_pointer_cast<FFmpegVideoSource>(baseSource);
    Expect(bool(source) && diag.code.empty(),
           "open FFmpeg CPU fallback source");
    if (!source) {
        return;
    }
    Expect(!source->IsZeroCopyEnabled(),
           "FFmpeg source reports CPU payload mode");

    FrameLease firstLease;
    Expect(AcquireLease(*source, 0.0, &firstLease),
           "acquire FFmpeg CPU frame 0");
    if (firstLease.IsValid()) {
        CheckCpuLease(firstLease, 64, 48, "FFmpeg CPU frame 0");
        const PlanePayload *plane =
            firstLease.FindPlane(PlaneRole::Color);
        const CpuTexturePayload *cpu =
            plane ? std::get_if<CpuTexturePayload>(&plane->data) : nullptr;
        Expect(cpu && cpu->data, "FFmpeg CPU frame 0 pixels");
        if (cpu && cpu->data) {
            const size_t cidx = (8u * 64u + (64u - 12u)) * 4u;
            Expect(cpu->data[cidx + 1] > cpu->data[cidx + 0],
                   "FFmpeg frame 0 green-dominant color patch");
        }
    }

    FrameLease laterLease;
    Expect(AcquireLease(*source, 20.0 / 24.0, &laterLease),
           "acquire FFmpeg CPU frame 20");
    if (firstLease.IsValid() && laterLease.IsValid()) {
        const PlanePayload *p0 = firstLease.FindPlane(PlaneRole::Color);
        const PlanePayload *p20 = laterLease.FindPlane(PlaneRole::Color);
        const CpuTexturePayload *c0 =
            p0 ? std::get_if<CpuTexturePayload>(&p0->data) : nullptr;
        const CpuTexturePayload *c20 =
            p20 ? std::get_if<CpuTexturePayload>(&p20->data) : nullptr;
        Expect(c0 && c20 && c0->data && c20->data,
               "FFmpeg CPU frame pixel pointers");
        if (c0 && c20 && c0->data && c20->data) {
            const size_t i = (8u * 64u + 8u) * 4u;
            const int l0 = c0->data[i] + c0->data[i + 1] + c0->data[i + 2];
            const int l20 =
                c20->data[i] + c20->data[i + 1] + c20->data[i + 2];
            Expect(l20 > l0,
                   "FFmpeg decoded frames change with time");
            const size_t cidx = (8u * 64u + (64u - 12u)) * 4u;
            Expect(c20->data[cidx + 0] > c20->data[cidx + 1],
                   "FFmpeg frame 20 red-dominant color patch");
            Expect(c0->data[cidx + 3] > 200 &&
                       c20->data[cidx + 3] > 200,
                   "FFmpeg RGBA conversion preserves opaque alpha");
        }
    }

    // Requesting GPU zero-copy with CPU fallback disabled is an explicit
    // UnsupportedBackend error (no silent static fallback).
    SourceOpenRequest requireGpu =
        MakeOpenRequest("ffmpeg-video", h264Path);
    requireGpu.parameters["backend"] = std::string("metal");
    requireGpu.parameters["cpuFallback"] = false;
    diag = Diagnostic();
    auto gpuOnly = registry->ResolveSource(requireGpu, &diag);
    Expect(!gpuOnly &&
               diag.code == DiagnosticCodes::UnsupportedBackend &&
               !diag.message.empty(),
           "FFmpeg explicit zero-copy request without fallback rejected");

    SourceOpenRequest zeroCopyOnly =
        MakeOpenRequest("ffmpeg-video", h264Path);
    zeroCopyOnly.parameters["zeroCopy"] = true;
    zeroCopyOnly.parameters["cpuFallback"] = false;
    diag = Diagnostic();
    auto zeroCopySource = registry->ResolveSource(zeroCopyOnly, &diag);
    Expect(!zeroCopySource &&
               diag.code == DiagnosticCodes::UnsupportedBackend,
           "FFmpeg zeroCopy=true without fallback rejected");

    // Requesting GPU with default fallback negotiates CPU payloads and
    // accounts for fallback decode frames.
    SourceOpenRequest gpuFallback =
        MakeOpenRequest("ffmpeg-video", h264Path);
    gpuFallback.parameters["backend"] = std::string("metal");
    diag = Diagnostic();
    auto fallbackBase = registry->ResolveSource(gpuFallback, &diag);
    auto fallback = std::dynamic_pointer_cast<FFmpegVideoSource>(fallbackBase);
    Expect(bool(fallback) && diag.code.empty(),
           "FFmpeg GPU request negotiates CPU fallback");
    if (fallback) {
        FrameLease lease;
        Expect(AcquireLease(*fallback, 0.0, &lease),
               "acquire negotiated CPU fallback frame");
        if (lease.IsValid()) {
            CheckCpuLease(lease, 64, 48, "negotiated CPU fallback lease");
        }
        Expect(fallback->GetStats().cpuFallbackFrames >= 1,
               "FFmpeg negotiated fallback frame accounted");
    }
}

void TestPlaybackScrubAndLeaseLifecycle()
{
    const std::string h264Path = MediaPath("file_video_h264.mov");
    auto registry = CreateDynamicTextureRegistry();
    RegisterFFmpegVideoProvider(*registry);

    Diagnostic diag;
    auto baseSource = registry->ResolveSource(
        MakeOpenRequest("ffmpeg-video", h264Path), &diag);
    auto source = std::dynamic_pointer_cast<FFmpegVideoSource>(baseSource);
    Expect(bool(source) && diag.code.empty(),
           "open FFmpeg H.264 source for scheduler test");
    if (!source) {
        return;
    }

    int callbackCount = 0;
    const SubscriptionId subscription = source->Subscribe(
        [&callbackCount](const Readiness &) { ++callbackCount; });

    const double fps = source->GetFrameRate();
    MediaRange exact0;
    exact0.start = 0.0;
    exact0.end = 0.0;
    const Readiness initial = source->GetReadiness(0.0, exact0);
    Expect(initial.state != ReadinessState::Ready,
           "FFmpeg source not ready before prefetch");

    auto scheduler = CreateDynamicTextureScheduler();
    ConsumerHandleId handle = scheduler->RegisterConsumer(
        source->GetKey(), source,
        PlaneMaskFromRole(PlaneRole::Color), 0);

    FrameContext context;
    context.nowSeconds = 0.0;
    context.defaultTargetTime = 0.0;
    context.defaultTolerance = 0.4 / fps;

    CommitDecision first;
    bool bound = false;
    const double deadline = NowSeconds() + 5.0;
    while (NowSeconds() < deadline) {
        scheduler->PrepareFrame(context);
        first = scheduler->TryCommit(handle);
        if (first.action == CommitAction::BindNewLease) {
            bound = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Expect(bound && first.HasLease() && first.generation == 1,
           "FFmpeg scheduler binds first decoded frame");
    if (bound && first.HasLease()) {
        CheckCpuLease(*first.lease, 64, 48, "first FFmpeg scheduler lease");
        Expect(std::fabs(first.lease->frameTime) < 0.01,
               "FFmpeg first frame time near zero");
        Expect(callbackCount > 0,
               "FFmpeg source readiness callback invoked");
    }
    const auto lease0 = first.lease;
    const uint64_t decodedAfterFirst = source->GetStats().framesDecoded;

    scheduler->PrepareFrame(context);
    CommitDecision same = scheduler->TryCommit(handle);
    Expect(same.action == CommitAction::NoChange,
           "FFmpeg unchanged target returns NoChange");
    Expect(source->GetStats().framesDecoded == decodedAfterFirst,
           "FFmpeg unchanged target does not decode again");

    const uint64_t prefetchBeforePlay =
        source->GetStats().prefetchRequests;
    context.playing = true;
    context.playbackRate = 1.0;
    scheduler->PrepareFrame(context);
    Expect(source->GetStats().prefetchRequests > prefetchBeforePlay,
           "FFmpeg playing context issues lookahead prefetch");
    context.playing = false;
    context.playbackRate = 1.0;

    context.defaultTargetTime = 3.0 / fps;
    context.nowSeconds = 3.0 / fps;
    CommitDecision second;
    bound = false;
    const double deadline2 = NowSeconds() + 5.0;
    while (NowSeconds() < deadline2) {
        scheduler->PrepareFrame(context);
        second = scheduler->TryCommit(handle);
        if (second.action == CommitAction::BindNewLease) {
            bound = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Expect(bound && second.HasLease() &&
               second.generation > first.generation,
           "FFmpeg advancing target binds new generation");
    if (second.HasLease()) {
        Expect(std::fabs(second.lease->frameTime - 3.0 / fps) < 0.01,
               "FFmpeg frame 3 time");
        CheckCpuLease(*second.lease, 64, 48, "FFmpeg frame 3 lease");
    }
    scheduler->NotifyLeaseComplete(handle);
    Expect(scheduler->GetStats().leasesOutstanding == 1,
           "FFmpeg old lease retired after NotifyLeaseComplete");
    Expect(lease0 && lease0->IsReleased(),
           "FFmpeg previous lease released after GPU completion signal");

    // Rapid scrub: jump forward/backward; final target wins.
    for (double t : { 10.0 / fps, 2.0 / fps, 6.0 / fps }) {
        context.defaultTargetTime = t;
        context.nowSeconds = t;
        scheduler->PrepareFrame(context);
    }
    CommitDecision scrub;
    bound = false;
    const double deadline3 = NowSeconds() + 5.0;
    while (NowSeconds() < deadline3) {
        scheduler->PrepareFrame(context);
        scrub = scheduler->TryCommit(handle);
        if (scrub.action == CommitAction::BindNewLease) {
            bound = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Expect(bound && scrub.HasLease() &&
               std::fabs(scrub.lease->frameTime - 6.0 / fps) < 0.01,
           "FFmpeg scrub settles on final target frame");
    Expect(source->GetStats().flushes >= 1,
           "FFmpeg scrub issued source Flush");
    Expect(scheduler->GetStats().prefetchIssued >= 1,
           "FFmpeg scheduler issued prefetch requests");
    Expect(scheduler->GetStats().leasesOutstanding <= 2,
           "FFmpeg scrub lease count bounded");
    scheduler->NotifyLeaseComplete(handle);

    // Non-blocking render path check on a fresh source.
    auto nonBlockingBase = registry->ResolveSource(
        MakeOpenRequest("ffmpeg-video", h264Path), &diag);
    auto nonBlocking =
        std::dynamic_pointer_cast<FFmpegVideoSource>(nonBlockingBase);
    if (nonBlocking) {
        AcquireRequest req;
        req.targetTime = 12.0 / fps;
        req.acceptableRange = RangeAround(req.targetTime, 0.4 / fps);
        req.planeMask = PlaneMaskFromRole(PlaneRole::Color);
        const double t0 = NowSeconds();
        nonBlocking->Prefetch(req);
        FrameLease earlyLease;
        const Readiness early =
            nonBlocking->TryAcquire(req, &earlyLease);
        const double elapsed = NowSeconds() - t0;
        Expect(elapsed < 0.25,
               "FFmpeg Prefetch+TryAcquire return without blocking decode");
        Expect(!earlyLease.IsValid() ||
                   early.state == ReadinessState::Ready,
               "FFmpeg early TryAcquire pending or ready, not blocking");
    }

    scheduler->UnregisterConsumer(handle);
    Expect(scheduler->GetStats().leasesOutstanding == 0,
           "FFmpeg unregister releases committed lease");
    Expect(source->GetStats().activeLeases == 0,
           "FFmpeg no active provider leases after unregister");
    Expect(source->GetStats().leasesCreated ==
               source->GetStats().leasesReleased,
           "FFmpeg lease created/released accounting");
    source->Unsubscribe(subscription);

    // decodeDelayMs hook: pending readiness before decode completes, then
    // coalesced Flush/new-epoch request settles on the final target.
    SourceOpenRequest delayedRequest =
        MakeOpenRequest("ffmpeg-video", h264Path);
    delayedRequest.parameters["decodeDelayMs"] = 80.0;
    auto delayedBase = registry->ResolveSource(delayedRequest, &diag);
    auto delayed = std::dynamic_pointer_cast<FFmpegVideoSource>(delayedBase);
    if (delayed) {
        AcquireRequest req;
        req.targetTime = 10.0 / fps;
        req.acceptableRange = RangeAround(req.targetTime, 0.4 / fps);
        req.planeMask = PlaneMaskFromRole(PlaneRole::Color);
        delayed->Prefetch(req);
        const Readiness pending =
            delayed->GetReadiness(req.targetTime, req.acceptableRange);
        Expect(pending.state == ReadinessState::Pending ||
                   pending.state == ReadinessState::Idle,
               "FFmpeg delayed decode reports pending/idle before ready");
        delayed->Flush(req.targetTime);
        delayed->Flush(2.0 / fps);
        FrameLease finalLease;
        Expect(AcquireLease(*delayed, 2.0 / fps, &finalLease),
               "FFmpeg Flush/new-epoch request settles final target");
        if (finalLease.IsValid()) {
            Expect(std::fabs(finalLease.frameTime - 2.0 / fps) < 0.01,
                   "FFmpeg final target after Flush");
        }
        Expect(delayed->GetStats().flushes >= 2,
               "FFmpeg source Flush count accounted");
    }
}

void TestFailureFallbackAndRecovery()
{
    const std::string h264Path = MediaPath("file_video_h264.mov");
    auto registry = CreateDynamicTextureRegistry();
    RegisterFFmpegVideoProvider(*registry);

    Diagnostic diag;
    auto baseSource = registry->ResolveSource(
        MakeOpenRequest("ffmpeg-video", h264Path), &diag);
    auto source = std::dynamic_pointer_cast<FFmpegVideoSource>(baseSource);
    Expect(bool(source) && diag.code.empty(),
           "open FFmpeg source for fallback test");
    if (!source) {
        return;
    }

    const double fps = source->GetFrameRate();
    auto scheduler = CreateDynamicTextureScheduler();
    ConsumerHandleId handle = scheduler->RegisterConsumer(
        source->GetKey(), source, PlaneMaskFromRole(PlaneRole::Color), 0);
    FrameContext ctx;
    ctx.defaultTargetTime = 100.0;
    ctx.nowSeconds = 0.0;
    ctx.defaultTolerance = 0.4 / fps;
    scheduler->PrepareFrame(ctx);
    CommitDecision outOfRange = scheduler->TryCommit(handle);
    Expect(outOfRange.action == CommitAction::ShowFallback,
           "FFmpeg out-of-range first request shows fallback");
    Expect(outOfRange.readiness.state == ReadinessState::Unavailable,
           "FFmpeg out-of-range readiness Unavailable");

    ctx.defaultTargetTime = 0.0;
    ctx.nowSeconds = 0.1;
    CommitDecision recovered;
    bool bound = false;
    const double deadline = NowSeconds() + 5.0;
    while (NowSeconds() < deadline) {
        scheduler->PrepareFrame(ctx);
        recovered = scheduler->TryCommit(handle);
        if (recovered.action == CommitAction::BindNewLease) {
            bound = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Expect(bound && recovered.HasLease(),
           "FFmpeg fallback recovers when valid frame is ready");
    if (recovered.HasLease()) {
        CheckCpuLease(*recovered.lease, 64, 48,
                      "FFmpeg recovered frame lease");
    }
    scheduler->UnregisterConsumer(handle);
    Expect(source->GetStats().activeLeases == 0,
           "FFmpeg fallback recovery releases leases");
}

void TestSessionIsolation()
{
    const std::string h264Path = MediaPath("file_video_h264.mov");
    auto registry = CreateDynamicTextureRegistry();
    RegisterFFmpegVideoProvider(*registry);

    Diagnostic diag;
    auto baseA = registry->ResolveSource(
        MakeOpenRequest("ffmpeg-video", h264Path), &diag);
    auto baseB = registry->ResolveSource(
        MakeOpenRequest("ffmpeg-video", h264Path), &diag);
    auto sourceA = std::dynamic_pointer_cast<FFmpegVideoSource>(baseA);
    auto sourceB = std::dynamic_pointer_cast<FFmpegVideoSource>(baseB);
    Expect(bool(sourceA) && bool(sourceB) && sourceA != sourceB,
           "FFmpeg same file opened as independent sources");
    if (!sourceA || !sourceB) {
        return;
    }
    const double fps = sourceA->GetFrameRate();
    FrameLease leaseA;
    FrameLease leaseB;
    Expect(AcquireLease(*sourceA, 0.0, &leaseA) &&
               AcquireLease(*sourceB, 4.0 / fps, &leaseB),
           "FFmpeg independent sources decode different targets");
    if (leaseA.IsValid() && leaseB.IsValid()) {
        Expect(std::fabs(leaseA.frameTime - leaseB.frameTime) > 0.05,
               "FFmpeg independent source frame times do not bleed");
    }
    Expect(sourceA->GetStats().activeLeases == 1 &&
               sourceB->GetStats().activeLeases == 1,
           "FFmpeg per-source lease accounting");
}

} // namespace

int main()
{
    TestRegistryResolutionAndMetadata();
    TestPayloadNegotiation();
    TestPlaybackScrubAndLeaseLifecycle();
    TestFailureFallbackAndRecovery();
    TestSessionIsolation();

    if (g_failures != 0) {
        std::fprintf(stderr,
            "ffmpeg video provider smoke: %d/%d checks FAILED\n",
            g_failures, g_checks);
        return 1;
    }
    std::printf("ffmpeg video provider smoke: OK (%d checks)\n", g_checks);
    return 0;
}
