//
// Copyright 2026
//
// File-video provider smoke tests: AVFoundation/VideoToolbox decode through
// the contract, zero-copy CVPixelBuffer/IOSurface leases, scheduling/scrub,
// CPU fallback, surface lifetime under cache eviction, and failure/fallback.
#include "usdDynamicTextures/FileVideoProvider.h"
#include "usdDynamicTextures/DynamicTextureScheduler.h"

#include "pxr/base/gf/vec2i.h"

#include <CoreVideo/CoreVideo.h>
#include <IOSurface/IOSurface.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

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
    FileVideoSource &source,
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

void CheckGpuLease(
    const FrameLease &lease,
    uint32_t expectedWidth,
    uint32_t expectedHeight,
    const char *expectedEncoding,
    const char *label)
{
    Expect(lease.IsValid(), label);
    const PlanePayload *plane = lease.FindPlane(PlaneRole::Color);
    Expect(plane != nullptr && plane->IsGpu(), label);
    if (!plane) {
        return;
    }
    const GpuTexturePayload *gpu =
        std::get_if<GpuTexturePayload>(&plane->data);
    Expect(gpu != nullptr && gpu->zeroCopy &&
               gpu->backend == GpuBackend::Metal &&
               gpu->owner != nullptr &&
               gpu->handleType == TfToken("CVPixelBuffer") &&
               gpu->handles.size() == 1,
           label);
    Expect(plane->descriptor.planeCount == 2,
           "biplanar color descriptor planeCount == 2");
    Expect(plane->descriptor.format.layout == PlaneLayout::YCbCrY &&
               plane->descriptor.format.dataType == PlaneDataType::UNorm8 &&
               plane->descriptor.format.channelCount == 3 &&
               plane->descriptor.format.bitDepth == 8 &&
               plane->descriptor.format.colorSpace == ColorSpace::Rec709 &&
               plane->descriptor.format.ycbcrMatrix ==
                   YCbCrMatrix::BT709 &&
               plane->descriptor.format.ycbcrRange ==
                   YCbCrRange::Limited &&
               plane->descriptor.format.origin == TextureOrigin::TopLeft,
           "native YCbCr plane metadata");
    if (expectedEncoding) {
        Expect(plane->descriptor.format.encodingName ==
                   TfToken(expectedEncoding),
               "native YCbCr encoding token");
    }
    Expect(plane->completion.IsValid() &&
               plane->completion.kind == CompletionKind::Immediate,
           "decoded GPU lease completion immediate");

    CVPixelBufferRef pixelBuffer = FileVideoGetPixelBuffer(*plane);
    Expect(pixelBuffer != nullptr, "CVPixelBuffer handle decodes");
    if (pixelBuffer) {
        Expect(CVPixelBufferGetWidth(pixelBuffer) == expectedWidth &&
                   CVPixelBufferGetHeight(pixelBuffer) == expectedHeight,
               "CVPixelBuffer dimensions");
        Expect(CVPixelBufferGetPlaneCount(pixelBuffer) == 2,
               "CVPixelBuffer biplanar plane count");
        Expect(CVPixelBufferGetIOSurface(pixelBuffer) != nullptr,
               "CVPixelBuffer is IOSurface-backed");
    }
}

void TestRegistryResolutionAndMetadata()
{
    const std::string h264Path = MediaPath("file_video_h264.mov");
    const std::string proresPath = MediaPath("file_video_prores.mov");

    auto registry = CreateDynamicTextureRegistry();
    RegisterFileVideoProvider(*registry);

    Diagnostic diag;
    std::shared_ptr<DynamicTextureSource> source =
        registry->ResolveSource(
            MakeOpenRequest("file-video", h264Path), &diag);
    Expect(bool(source) && diag.code.empty(),
           "resolve explicit file-video source");
    if (source) {
        const SourceCapabilities caps = source->GetCapabilities();
        Expect(caps.kind == SourceKind::FileVideo &&
                   caps.seekable && caps.deterministic &&
                   !caps.realtime && !caps.latestFrameOnly,
               "file-video capabilities");
        Expect(std::fabs(caps.nominalFrameRate - 24.0) < 1e-6,
               "file-video frame rate");
        Expect(caps.planes == PlaneMaskFromRole(PlaneRole::Color),
               "file-video Color plane mask");
        Expect(caps.planeDescriptors.size() == 1 &&
                   caps.planeDescriptors[0].planeCount == 2 &&
                   caps.planeDescriptors[0].dimensions == GfVec2i(64, 48) &&
                   caps.planeDescriptors[0].format.encodingName ==
                       TfToken("420v"),
               "H.264 biplanar capability descriptor");
        const TimingHints hints = source->GetTimingHints();
        Expect(hints.latency.IsValid() &&
                   hints.latency.maxSeconds > 0.0 &&
                   hints.seekLatencySeconds > 0.0 &&
                   hints.preroll.frames > 0 &&
                   hints.preferredLookaheadSeconds > 0.0,
               "file-video timing hints");
        Expect(!caps.supportedBackends.empty() &&
                   caps.supportedBackends[0] == GpuBackend::Metal,
               "file-video Metal backend capability");

        auto * const fileSource =
            dynamic_cast<FileVideoSource *>(source.get());
        Expect(fileSource != nullptr,
               "resolved source is FileVideoSource");
        if (fileSource) {
            Expect(fileSource->IsOpen() &&
                       std::fabs(fileSource->GetDurationSeconds() - 1.0) <
                           1e-3 &&
                       fileSource->GetNativeDimensions() ==
                           GfVec2i(64, 48) &&
                       fileSource->IsZeroCopyEnabled(),
                   "file-video metadata");
        }
    }

    // Legacy/plain movie path resolution by extension.
    source = registry->ResolveSource(
        MakeOpenRequest("", h264Path), &diag);
    Expect(bool(source) && diag.code.empty(),
           "resolve plain .mov path by extension");

    // ProRes gets a 4:2:2 native biplanar payload.
    source = registry->ResolveSource(
        MakeOpenRequest("file-video", proresPath), &diag);
    Expect(bool(source) && diag.code.empty(),
           "resolve ProRes file-video source");
    if (source) {
        const SourceCapabilities caps = source->GetCapabilities();
        Expect(!caps.planeDescriptors.empty() &&
                   caps.planeDescriptors[0].format.encodingName ==
                       TfToken("422v"),
               "ProRes capability encoding 422v");
        auto * const prores = dynamic_cast<FileVideoSource *>(source.get());
        FrameLease lease;
        Expect(prores && AcquireLease(*prores, 2.0 / 24.0, &lease),
               "acquire ProRes zero-copy frame");
        if (prores && lease.IsValid()) {
            CheckGpuLease(lease, 64, 48, "422v", "ProRes GPU lease");
            Expect(lease.FindPlane(PlaneRole::Color) &&
                       lease.FindPlane(PlaneRole::Color)->descriptor.format
                           .encodingName == TfToken("422v"),
                   "ProRes lease encoding 422v");
        }
    }

    // Missing file yields an explicit open diagnostic.
    diag = Diagnostic();
    source = registry->ResolveSource(
        MakeOpenRequest("file-video", MediaPath("does_not_exist.mov")),
        &diag);
    Expect(!source && diag.code == DiagnosticCodes::SourceOpenFailed &&
               !diag.message.empty(),
           "missing video produces SourceOpenFailed diagnostic");

    // Corrupt video file with a valid extension fails to open.
    const std::string corruptPath =
        MediaPath("dyntex_corrupt_test.mov");
    {
        std::ofstream out(corruptPath, std::ios::binary);
        out << "this is not a QuickTime movie";
    }
    diag = Diagnostic();
    source = registry->ResolveSource(
        MakeOpenRequest("file-video", corruptPath), &diag);
    Expect(!source && diag.code == DiagnosticCodes::SourceOpenFailed,
           "corrupt video produces SourceOpenFailed diagnostic");
    std::remove(corruptPath.c_str());

    // Unknown extension is not claimed by the file-video provider.
    diag = Diagnostic();
    source = registry->ResolveSource(
        MakeOpenRequest("", MediaPath("not_video.png")), &diag);
    Expect(!source && diag.code == DiagnosticCodes::SourceMissing,
           "non-video extension not claimed");
}

void TestPlaybackScrubAndLeaseLifecycle()
{
    const std::string h264Path = MediaPath("file_video_h264.mov");
    auto registry = CreateDynamicTextureRegistry();
    RegisterFileVideoProvider(*registry);

    Diagnostic diag;
    auto baseSource = registry->ResolveSource(
        MakeOpenRequest("file-video", h264Path), &diag);
    auto fileSource = std::dynamic_pointer_cast<FileVideoSource>(baseSource);
    Expect(bool(fileSource) && diag.code.empty(),
           "open H.264 source for scheduler test");
    if (!fileSource) {
        return;
    }

    int callbackCount = 0;
    const SubscriptionId subscription = fileSource->Subscribe(
        [&callbackCount](const Readiness &) { ++callbackCount; });

    const double fps = fileSource->GetFrameRate();
    MediaRange exact0;
    exact0.start = 0.0;
    exact0.end = 0.0;
    const Readiness initial = fileSource->GetReadiness(0.0, exact0);
    Expect(initial.state != ReadinessState::Ready,
           "source not ready before prefetch");

    auto scheduler = CreateDynamicTextureScheduler();
    ConsumerHandleId handle = scheduler->RegisterConsumer(
        fileSource->GetKey(), fileSource,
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
           "scheduler binds first decoded video frame");
    if (bound && first.HasLease()) {
        CheckGpuLease(*first.lease, 64, 48, "420v",
                      "first scheduler GPU lease");
        Expect(std::fabs(first.lease->frameTime) < 0.01,
               "first frame time near zero");
        Expect(callbackCount > 0,
               "source readiness callback invoked on decode");
    }
    const auto lease0 = first.lease;
    const uint64_t decodedAfterFirst =
        fileSource->GetStats().framesDecoded;

    // Camera-only re-render at the same target: no change/commit.
    scheduler->PrepareFrame(context);
    CommitDecision same = scheduler->TryCommit(handle);
    Expect(same.action == CommitAction::NoChange,
           "unchanged target returns NoChange");
    Expect(fileSource->GetStats().framesDecoded == decodedAfterFirst,
           "unchanged target does not decode again");

    // Playing context issues a lookahead/preroll prefetch for a future target.
    const uint64_t prefetchBeforePlay =
        fileSource->GetStats().prefetchRequests;
    context.playing = true;
    context.playbackRate = 1.0;
    scheduler->PrepareFrame(context);
    Expect(fileSource->GetStats().prefetchRequests > prefetchBeforePlay,
           "playing context issues lookahead preroll prefetch");
    context.playing = false;
    context.playbackRate = 1.0;

    // Advance to frame 3: new generation binds; old lease retires only on
    // NotifyLeaseComplete.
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
           "advancing target binds new generation");
    if (second.HasLease()) {
        Expect(std::fabs(second.lease->frameTime - 3.0 / fps) < 0.01,
               "frame 3 time");
        CheckGpuLease(*second.lease, 64, 48, "420v",
                      "frame 3 GPU lease");
    }
    scheduler->NotifyLeaseComplete(handle);
    Expect(scheduler->GetStats().leasesOutstanding == 1,
           "old lease retired after NotifyLeaseComplete");
    Expect(lease0 && lease0->IsReleased(),
           "previous lease released after GPU completion signal");

    // Rapid scrub: jump forward/backward within a frame; final target wins,
    // obsolete pending decode work is flushed, no leases leak.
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
           "scrub settles on final target frame");
    Expect(fileSource->GetStats().flushes >= 1,
           "scrub issued source Flush");
    Expect(scheduler->GetStats().prefetchIssued >= 1,
           "scheduler issued prefetch requests");
    Expect(scheduler->GetStats().leasesOutstanding <= 2,
           "scrub lease count bounded");
    scheduler->NotifyLeaseComplete(handle);

    // Non-blocking render path check on a fresh source.
    auto nonBlockingSource = registry->ResolveSource(
        MakeOpenRequest("file-video", h264Path), &diag);
    auto nonBlocking = std::dynamic_pointer_cast<FileVideoSource>(
        nonBlockingSource);
    if (nonBlocking) {
        AcquireRequest req;
        req.targetTime = 12.0 / fps;
        req.acceptableRange =
            RangeAround(req.targetTime, 0.4 / fps);
        req.planeMask = PlaneMaskFromRole(PlaneRole::Color);
        const double t0 = NowSeconds();
        nonBlocking->Prefetch(req);
        FrameLease earlyLease;
        const Readiness early =
            nonBlocking->TryAcquire(req, &earlyLease);
        const double elapsed = NowSeconds() - t0;
        Expect(elapsed < 0.25,
               "Prefetch+TryAcquire return without blocking decode");
        Expect(!earlyLease.IsValid() ||
                   early.state == ReadinessState::Ready,
               "early TryAcquire is either pending or ready, not blocking");
    }

    scheduler->UnregisterConsumer(handle);
    Expect(scheduler->GetStats().leasesOutstanding == 0,
           "unregister releases committed lease");
    Expect(fileSource->GetStats().activeLeases == 0,
           "no active provider leases after unregister");
    Expect(fileSource->GetStats().leasesCreated ==
               fileSource->GetStats().leasesReleased,
           "lease created/released accounting");
    fileSource->Unsubscribe(subscription);
}

void TestZeroCopySurfaceLifetimeUnderLoad()
{
    const std::string h264Path = MediaPath("file_video_h264.mov");
    auto registry = CreateDynamicTextureRegistry();
    RegisterFileVideoProvider(*registry);

    SourceOpenRequest request =
        MakeOpenRequest("file-video", h264Path);
    request.parameters["cacheFrames"] = 2u;
    Diagnostic diag;
    auto baseSource =
        registry->ResolveSource(request, &diag);
    auto source = std::dynamic_pointer_cast<FileVideoSource>(baseSource);
    Expect(bool(source) && diag.code.empty(),
           "open small-cache source for surface lifetime test");
    if (!source) {
        return;
    }

    const double fps = source->GetFrameRate();
    std::vector<FrameLease> leases;
    std::vector<CVPixelBufferRef> pixelBuffers;
    for (int frame = 0; frame < 4; ++frame) {
        FrameLease lease;
        Expect(AcquireLease(*source, double(frame) / fps, &lease),
               "acquire zero-copy frame before cache churn");
        if (!lease.IsValid()) {
            continue;
        }
        const PlanePayload *plane = lease.FindPlane(PlaneRole::Color);
        CVPixelBufferRef pb = plane ? FileVideoGetPixelBuffer(*plane)
                                    : nullptr;
        Expect(pb != nullptr &&
                   CVPixelBufferGetIOSurface(pb) != nullptr,
               "held lease keeps IOSurface-backed pixel buffer");
        if (pb) {
            pixelBuffers.push_back(pb);
        }
        leases.push_back(std::move(lease));
    }
    Expect(leases.size() == 4, "acquired four concurrent leases");
    Expect(source->GetStats().activeLeases == leases.size(),
           "active lease count tracks acquired leases");

    // Decode many more frames so the 2-entry cache evicts the old frames
    // while their leases remain outstanding.
    for (int frame = 8; frame < 16; ++frame) {
        FrameLease extra;
        Expect(AcquireLease(*source, double(frame) / fps, &extra),
               "acquire evicting frame");
    }
    Expect(bool(source),
           "source remains valid");
    for (CVPixelBufferRef pb : pixelBuffers) {
        Expect(pb != nullptr &&
                   CVPixelBufferGetWidth(pb) == 64 &&
                   CVPixelBufferGetHeight(pb) == 48 &&
                   CVPixelBufferGetIOSurface(pb) != nullptr,
               "evicted cache frame stays alive while lease is held");
    }

    const uint64_t createdBefore = source->GetStats().leasesCreated;
    const uint64_t releasedBefore = source->GetStats().leasesReleased;
    leases.clear();
    Expect(source->GetStats().activeLeases == 0,
           "releasing all leases drops active count to zero");
    Expect(source->GetStats().leasesCreated >= createdBefore &&
               source->GetStats().leasesReleased > releasedBefore &&
               source->GetStats().leasesCreated ==
                   source->GetStats().leasesReleased,
           "surface lease release accounting under load");
}

void TestCPUFallbackAndFailurePolicy()
{
    const std::string h264Path = MediaPath("file_video_h264.mov");
    auto registry = CreateDynamicTextureRegistry();
    RegisterFileVideoProvider(*registry);

    SourceOpenRequest cpuRequest =
        MakeOpenRequest("file-video", h264Path);
    cpuRequest.parameters["backend"] = std::string("cpu");
    Diagnostic diag;
    auto baseSource = registry->ResolveSource(cpuRequest, &diag);
    auto source = std::dynamic_pointer_cast<FileVideoSource>(baseSource);
    Expect(bool(source) && diag.code.empty(),
           "open CPU fallback source");
    if (!source) {
        return;
    }
    Expect(!source->IsZeroCopyEnabled(),
           "backend=cpu disables zero-copy");
    const SourceCapabilities caps = source->GetCapabilities();
    Expect(!caps.planeDescriptors.empty() &&
               caps.planeDescriptors[0].format.layout ==
                   PlaneLayout::FourChannel &&
               caps.planeDescriptors[0].format.channelCount == 4 &&
               caps.planeDescriptors[0].planeCount == 1,
           "CPU fallback capability descriptor");

    const double fps = source->GetFrameRate();
    FrameLease firstLease;
    Expect(AcquireLease(*source, 0.0, &firstLease),
           "acquire CPU fallback frame 0");
    if (firstLease.IsValid()) {
        const PlanePayload *plane =
            firstLease.FindPlane(PlaneRole::Color);
        Expect(plane && plane->IsCpu(), "CPU fallback payload");
        if (plane) {
            const CpuTexturePayload *cpu =
                std::get_if<CpuTexturePayload>(&plane->data);
            Expect(cpu && cpu->IsValid() && cpu->owner &&
                       cpu->byteSize == 64u * 48u * 4u &&
                       cpu->rowStrideBytes == 64u * 4u,
                   "CPU fallback RGBA byte layout");
            Expect(plane->descriptor.format.layout ==
                       PlaneLayout::FourChannel &&
                       plane->descriptor.format.colorSpace ==
                           ColorSpace::sRGB &&
                       plane->completion.kind ==
                           CompletionKind::Immediate,
                   "CPU fallback plane descriptor");
        }
    }

    FrameLease laterLease;
    Expect(AcquireLease(*source, 20.0 / fps, &laterLease),
           "acquire CPU fallback frame 20");
    Expect(firstLease.IsValid() && laterLease.IsValid(),
           "CPU fallback frames are valid");
    if (firstLease.IsValid() && laterLease.IsValid()) {
        const PlanePayload *p0 = firstLease.FindPlane(PlaneRole::Color);
        const PlanePayload *p20 = laterLease.FindPlane(PlaneRole::Color);
        const CpuTexturePayload *c0 =
            p0 ? std::get_if<CpuTexturePayload>(&p0->data) : nullptr;
        const CpuTexturePayload *c20 =
            p20 ? std::get_if<CpuTexturePayload>(&p20->data) : nullptr;
        Expect(c0 && c20 && c0->data && c20->data,
               "CPU fallback pixel pointers");
        if (c0 && c20 && c0->data && c20->data) {
            // Top-left luma patch ramps with frame index: sample (8, 8).
            const size_t i = (8u * 64u + 8u) * 4u;
            const int l0 = c0->data[i] + c0->data[i + 1] + c0->data[i + 2];
            const int l20 =
                c20->data[i] + c20->data[i + 1] + c20->data[i + 2];
            Expect(l20 > l0, "CPU fallback decoded frames change with time");
            // Top-right color patch flips from green-dominant to
            // red-dominant between frame 0 and frame 20.
            const size_t cidx = (8u * 64u + (64u - 12u)) * 4u;
            Expect(c0->data[cidx + 1] > c0->data[cidx + 0],
                   "CPU fallback frame 0 green-dominant color patch");
            Expect(c20->data[cidx + 0] > c20->data[cidx + 1],
                   "CPU fallback frame 20 red-dominant color patch");
        }
    }

    // Failure fallback: scheduler target outside clip holds fallback, then
    // recovers when a valid target becomes ready.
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
           "out-of-range first request shows fallback");
    Expect(outOfRange.readiness.state ==
               ReadinessState::Unavailable,
           "out-of-range readiness Unavailable");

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
           "fallback recovers when valid frame is ready");
    scheduler->UnregisterConsumer(handle);
}

void TestSessionIsolation()
{
    const std::string h264Path = MediaPath("file_video_h264.mov");
    auto registry = CreateDynamicTextureRegistry();
    RegisterFileVideoProvider(*registry);

    Diagnostic diag;
    auto baseA = registry->ResolveSource(
        MakeOpenRequest("file-video", h264Path), &diag);
    auto baseB = registry->ResolveSource(
        MakeOpenRequest("file-video", h264Path), &diag);
    auto sourceA = std::dynamic_pointer_cast<FileVideoSource>(baseA);
    auto sourceB = std::dynamic_pointer_cast<FileVideoSource>(baseB);
    Expect(bool(sourceA) && bool(sourceB) && sourceA != sourceB,
           "same file opened as independent sources");
    if (!sourceA || !sourceB) {
        return;
    }
    const double fps = sourceA->GetFrameRate();
    FrameLease leaseA;
    FrameLease leaseB;
    Expect(AcquireLease(*sourceA, 0.0, &leaseA) &&
               AcquireLease(*sourceB, 4.0 / fps, &leaseB),
           "independent sources decode different targets");
    if (leaseA.IsValid() && leaseB.IsValid()) {
        Expect(std::fabs(leaseA.frameTime - leaseB.frameTime) > 0.05,
               "independent source frame times do not bleed");
    }
    Expect(sourceA->GetStats().activeLeases == 1 &&
               sourceB->GetStats().activeLeases == 1,
           "per-source lease accounting");
}

} // namespace

int main()
{
    TestRegistryResolutionAndMetadata();
    TestPlaybackScrubAndLeaseLifecycle();
    TestZeroCopySurfaceLifetimeUnderLoad();
    TestCPUFallbackAndFailurePolicy();
    TestSessionIsolation();

    if (g_failures != 0) {
        std::fprintf(stderr, "file video provider smoke: %d/%d checks FAILED\n",
                     g_failures, g_checks);
        return 1;
    }
    std::printf("file video provider smoke: OK (%d checks)\n", g_checks);
    return 0;
}
