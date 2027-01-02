//
// Copyright 2026
//
// Synthetic providers smoke tests: timecode bitmap font, procedural pattern,
// image sequence, and fake live camera integration with scheduler.
#include "usdDynamicTextures/DynamicTextureContract.h"
#include "usdDynamicTextures/DynamicTextureScheduler.h"
#include "usdDynamicTextures/SyntheticProviders.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace UsdDynamicTextures;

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

int CountForegroundPixels(const std::vector<uint8_t> &pixels,
                          const TimecodeFontOptions &options)
{
    int count = 0;
    for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
        if (pixels[i] == options.foreground[0] &&
            pixels[i + 1] == options.foreground[1] &&
            pixels[i + 2] == options.foreground[2] &&
            pixels[i + 3] == options.foreground[3]) {
            ++count;
        }
    }
    return count;
}

void TestRegistryAndTimecodeFormatting()
{
    auto registry = CreateDynamicTextureRegistry();
    RegisterSyntheticProviders(*registry);

    uint64_t frame = 0;
    Expect(FormatTimecode(0.0, 24.0, &frame) == "00:00:00:00" && frame == 0,
           "timecode frame 0");
    Expect(FormatTimecode(1.5, 24.0, &frame) == "00:00:01:12" && frame == 36,
           "timecode 1.5s at 24fps");
    Expect(FormatTimecode(3661.25, 24.0, &frame) == "01:01:01:06",
           "timecode hours/minutes/seconds/frames");
    Expect(FormatTimecode(-5.0, 24.0, &frame) == "00:00:00:00",
           "negative timecode clamps to zero");

    TimecodeFontOptions opts;
    uint32_t width = 0;
    uint32_t height = 0;
    std::string text;
    uint64_t outFrame = 0;
    std::vector<uint8_t> pixels =
        RenderTimecodeRgba(0.5, opts, &width, &height, &text, &outFrame);
    Expect(text == "00:00:00:12" && outFrame == 12, "rendered timecode text");
    Expect(width == 11u * 8u * 2u + 2u * 2u && height == 8u * 2u + 2u * 2u,
           "timecode auto dimensions");
    Expect(pixels.size() == size_t(width) * size_t(height) * 4u,
           "timecode pixel buffer size");
    Expect(CountForegroundPixels(pixels, opts) > 100,
           "timecode bitmap glyphs draw foreground pixels");
    // 8x8 font: colon has fewer foreground pixels than a digit.
    Expect(CountForegroundPixels(pixels, opts) <
           int(width * height), "timecode background remains");

    std::vector<uint8_t> pixels2 = RenderTimecodeRgba(1.0, opts);
    Expect(pixels != pixels2, "different timecodes render different pixels");
    std::vector<uint8_t> pixels1Again = RenderTimecodeRgba(0.5, opts);
    Expect(pixels == pixels1Again, "same timecode renders deterministically");

    Diagnostic diag;
    SourceOpenRequest req;
    req.key = SourceKey{ SyntheticProviderNames::Timecode, "tc", "view1" };
    std::shared_ptr<DynamicTextureSource> src =
        registry->ResolveSource(req, &diag);
    Expect(bool(src) && diag.code.empty(), "resolve timecode provider");
    auto caps = src->GetCapabilities();
    Expect(caps.kind == SourceKind::Procedural && caps.deterministic &&
           caps.seekable && !caps.latestFrameOnly, "timecode caps");
    Expect(caps.planes == PlaneMaskFromRole(PlaneRole::Color),
           "timecode color plane");
    Expect(!caps.planeDescriptors.empty() &&
           caps.planeDescriptors[0].dimensions ==
               GfVec2i(int(width), int(height)),
           "timecode caps dimensions match render");

    // Invalid provider params produce SourceOpenFailed.
    req.key = SourceKey{ SyntheticProviderNames::ImageSequence, "bad", "" };
    req.parameters["frameRate"] = 0.0;
    diag = Diagnostic();
    Expect(registry->ResolveSource(req, &diag) == nullptr &&
           diag.code == DiagnosticCodes::SourceOpenFailed,
           "invalid image sequence params rejected");
}

void TestTimecodeSourceWithScheduler()
{
    auto registry = CreateDynamicTextureRegistry();
    RegisterSyntheticProviders(*registry);
    SourceOpenRequest open;
    open.key = SourceKey{ SyntheticProviderNames::Timecode, "clock", "main" };
    open.parameters["scale"] = 1;
    open.parameters["padding"] = 1;
    open.parameters["width"] = 96;
    open.parameters["height"] = 12;
    open.parameters["frameRate"] = 24.0;
    Diagnostic diag;
    auto source = registry->ResolveSource(open, &diag);
    Expect(bool(source) && diag.code.empty(), "open timecode source");

    auto sched = CreateDynamicTextureScheduler();
    ConsumerHandleId h = sched->RegisterConsumer(
        open.key, source, PlaneMaskFromRole(PlaneRole::Color), 0);
    FrameContext ctx;
    ctx.defaultTargetTime = 0.0;
    ctx.nowSeconds = 0.0;
    sched->PrepareFrame(ctx);
    CommitDecision d0 = sched->TryCommit(h);
    Expect(d0.action == CommitAction::BindNewLease && d0.HasLease() &&
           d0.generation == 1, "timecode bind frame 0");
    const PlanePayload *plane =
        d0.lease ? d0.lease->FindPlane(PlaneRole::Color) : nullptr;
    Expect(plane && plane->IsCpu() &&
           plane->descriptor.dimensions == GfVec2i(96, 12),
           "timecode lease payload");
    const CpuTexturePayload *cpu =
        plane ? std::get_if<CpuTexturePayload>(&plane->data) : nullptr;
    Expect(cpu && cpu->byteSize == 96u * 12u * 4u, "timecode CPU bytes");
    std::vector<uint8_t> frame0Pixels;
    if (cpu && cpu->data && cpu->byteSize > 0) {
        frame0Pixels.assign(cpu->data, cpu->data + cpu->byteSize);
    }

    // A new frame index (1/24s) binds a new generation with different pixels.
    ctx.defaultTargetTime = 1.0 / 24.0;
    sched->PrepareFrame(ctx);
    CommitDecision d1 = sched->TryCommit(h);
    Expect(d1.action == CommitAction::BindNewLease && d1.generation == 2,
           "timecode frame 1 generation");
    const PlanePayload *plane1 =
        d1.lease ? d1.lease->FindPlane(PlaneRole::Color) : nullptr;
    const CpuTexturePayload *cpu1 =
        plane1 ? std::get_if<CpuTexturePayload>(&plane1->data) : nullptr;
    std::vector<uint8_t> frame1Pixels;
    if (cpu1 && cpu1->data && cpu1->byteSize > 0) {
        frame1Pixels.assign(cpu1->data, cpu1->data + cpu1->byteSize);
    }
    Expect(!frame0Pixels.empty() && !frame1Pixels.empty() &&
           frame0Pixels != frame1Pixels,
           "timecode frame content changes");
    sched->NotifyLeaseComplete(h);
    // Same target same frame: no new generation/no change.
    sched->PrepareFrame(ctx);
    CommitDecision d1again = sched->TryCommit(h);
    Expect(d1again.action == CommitAction::NoChange,
           "timecode same frame no change");
    sched->UnregisterConsumer(h);

    // Direct source readiness/acquire smoke.
    FrameLease lease;
    AcquireRequest req;
    req.targetTime = 1.0 / 24.0;
    req.acceptableRange.start = req.targetTime;
    req.acceptableRange.end = req.targetTime;
    Readiness ready = source->GetReadiness(req.targetTime, req.acceptableRange);
    Expect(ready.state == ReadinessState::Ready &&
           ready.frameTime && std::fabs(*ready.frameTime - 1.0 / 24.0) < 1e-9,
           "timecode readiness");
}

void TestPatternAndImageSequenceProviders()
{
    auto registry = CreateDynamicTextureRegistry();
    RegisterSyntheticProviders(*registry);

    SourceOpenRequest patReq;
    patReq.key = SourceKey{ SyntheticProviderNames::Pattern, "checker", "p1" };
    patReq.parameters["mode"] = std::string("checker");
    patReq.parameters["width"] = 16;
    patReq.parameters["height"] = 16;
    patReq.parameters["fps"] = 24.0;
    Diagnostic diag;
    auto pattern = registry->ResolveSource(patReq, &diag);
    Expect(bool(pattern) && diag.code.empty(), "resolve pattern provider");
    auto sched = CreateDynamicTextureScheduler();
    ConsumerHandleId hp = sched->RegisterConsumer(
        patReq.key, pattern, PlaneMaskFromRole(PlaneRole::Color), 0);
    FrameContext ctx;
    ctx.defaultTargetTime = 0.0;
    sched->PrepareFrame(ctx);
    CommitDecision p0 = sched->TryCommit(hp);
    Expect(p0.action == CommitAction::BindNewLease && p0.HasLease(),
           "pattern bind frame 0");
    std::vector<uint8_t> pattern0;
    if (p0.lease) {
        const auto *pp = p0.lease->FindPlane(PlaneRole::Color);
        const auto *cpu = pp ? std::get_if<CpuTexturePayload>(&pp->data) : nullptr;
        if (cpu && cpu->data) {
            pattern0.assign(cpu->data, cpu->data + cpu->byteSize);
        }
    }
    ctx.defaultTargetTime = 1.0 / 24.0;
    sched->PrepareFrame(ctx);
    CommitDecision p1 = sched->TryCommit(hp);
    Expect(p1.action == CommitAction::BindNewLease && p1.generation == 2,
           "pattern next frame generation");
    std::vector<uint8_t> pattern1;
    if (p1.lease) {
        const auto *pp = p1.lease->FindPlane(PlaneRole::Color);
        const auto *cpu = pp ? std::get_if<CpuTexturePayload>(&pp->data) : nullptr;
        if (cpu && cpu->data) {
            pattern1.assign(cpu->data, cpu->data + cpu->byteSize);
        }
    }
    Expect(!pattern0.empty() && !pattern1.empty() && pattern0 != pattern1,
           "pattern frames change");
    sched->UnregisterConsumer(hp);

    SourceOpenRequest seqReq;
    seqReq.key = SourceKey{ SyntheticProviderNames::ImageSequence, "seq", "s1" };
    seqReq.parameters["frameCount"] = 8;
    seqReq.parameters["frameRate"] = 24.0;
    seqReq.parameters["width"] = 8;
    seqReq.parameters["height"] = 8;
    auto seq = registry->ResolveSource(seqReq, &diag);
    Expect(bool(seq) && diag.code.empty(), "resolve image sequence");
    auto schedSeq = CreateDynamicTextureScheduler();
    ConsumerHandleId hs = schedSeq->RegisterConsumer(
        seqReq.key, seq, PlaneMaskFromRole(PlaneRole::Color), 0);
    FrameContext seqCtx;
    seqCtx.defaultTargetTime = 0.0;
    schedSeq->PrepareFrame(seqCtx);
    CommitDecision s0 = schedSeq->TryCommit(hs);
    Expect(s0.action == CommitAction::BindNewLease && s0.generation == 1 &&
           s0.lease &&
           std::fabs(s0.lease->frameTime - 0.0) < 1e-9,
           "image sequence bind frame 0");
    seqCtx.defaultTargetTime = 4.0 / 24.0;
    schedSeq->PrepareFrame(seqCtx);
    CommitDecision s4 = schedSeq->TryCommit(hs);
    Expect(s4.action == CommitAction::BindNewLease && s4.generation == 2 &&
           s4.lease &&
           std::fabs(s4.lease->frameTime - 4.0 / 24.0) < 1e-9,
           "image sequence frame 4");
    // Frame time is exact frame/fps; out-of-range target unavailable.
    MediaRange exact;
    exact.start = 4.0 / 24.0;
    exact.end = 4.0 / 24.0;
    Readiness r = seq->GetReadiness(4.0 / 24.0, exact);
    Expect(r.state == ReadinessState::Ready && r.frameTime &&
           std::fabs(*r.frameTime - 4.0 / 24.0) < 1e-9,
           "image sequence readiness frame 4");
    MediaRange outOfRange;
    outOfRange.start = 100.0;
    outOfRange.end = 100.0;
    Readiness rOut = seq->GetReadiness(100.0, outOfRange);
    Expect(rOut.state == ReadinessState::Unavailable,
           "image sequence out-of-range unavailable");
    schedSeq->UnregisterConsumer(hs);
}

void TestLiveCameraProvider()
{
    auto registry = CreateDynamicTextureRegistry();
    RegisterSyntheticProviders(*registry);

    SourceOpenRequest req;
    req.key = SourceKey{ SyntheticProviderNames::LiveCamera, "cam0", "feed" };
    req.parameters["width"] = 16;
    req.parameters["height"] = 16;
    req.parameters["staleToleranceSeconds"] = 0.5;
    Diagnostic diag;
    auto baseSource = registry->ResolveSource(req, &diag);
    Expect(bool(baseSource) && diag.code.empty(), "resolve live camera");
    auto live = std::dynamic_pointer_cast<LiveCameraSource>(baseSource);
    Expect(bool(live), "live source concrete type");
    if (!live) {
        return;
    }
    auto caps = live->GetCapabilities();
    Expect(caps.kind == SourceKind::LiveCamera && caps.realtime &&
           caps.latestFrameOnly && !caps.seekable && !caps.deterministic,
           "live camera caps");

    // Ready callback delivery via PushFrame, and no-frame Idle state.
    int callbackCount = 0;
    live->Subscribe([&callbackCount](const Readiness &) {
        ++callbackCount;
    });
    MediaRange exact;
    exact.start = 0.0;
    exact.end = 0.0;
    Expect(live->GetReadiness(0.0, exact).state == ReadinessState::Idle,
           "live camera idle before first frame");

    auto sched = CreateDynamicTextureScheduler();
    FallbackConfig fallback;
    fallback.allowStale = true;
    fallback.maxStaleSeconds = 0.5;
    ConsumerHandleId h = sched->RegisterConsumer(
        req.key, live, PlaneMaskFromRole(PlaneRole::Color), 0, fallback);
    FrameContext ctx;
    ctx.defaultTargetTime = 10.0;
    ctx.nowSeconds = 0.0;
    sched->PrepareFrame(ctx);
    Expect(sched->TryCommit(h).action == CommitAction::ShowFallback,
           "live no-frame fallback");
    Expect(callbackCount == 0, "no callback before push");

    live->PushFrame(10.0, 3);
    Expect(callbackCount == 1, "push frame notifies subscriber");
    Expect(live->GetFrameGeneration() == 1, "live generation after first push");

    exact.start = 10.0;
    exact.end = 10.0;
    Readiness ready = live->GetReadiness(10.0, exact);
    Expect(ready.state == ReadinessState::Ready && ready.frameTime &&
           std::fabs(*ready.frameTime - 10.0) < 1e-9,
           "live exact frame ready");

    sched->PrepareFrame(ctx);
    CommitDecision d = sched->TryCommit(h);
    Expect(d.action == CommitAction::BindNewLease && d.generation == 1 &&
           d.HasLease(), "live bind ready frame");
    Expect(d.HasLease() && d.lease->FindPlane(PlaneRole::Color) &&
           d.lease->FindPlane(PlaneRole::Color)->IsCpu(),
           "live lease color CPU plane");

    // New push -> new generation; target 10.2 is stale by 0.2 within budget.
    live->PushFrame(10.2, 4);
    ctx.defaultTargetTime = 10.2;
    sched->PrepareFrame(ctx);
    CommitDecision d2 = sched->TryCommit(h);
    Expect(d2.action == CommitAction::BindNewLease && d2.generation == 2,
           "live new capture generation");
    Expect(d2.HasLease() && d2.lease->FindPlane(PlaneRole::Color) != nullptr,
           "live new frame lease");

    // New capture generation at 10.2; request target 10.6 is stale by 0.4
    // within fallback stale budget (.5), so a new generation is accepted stale.
    live->PushFrame(10.2, 6);
    ctx.defaultTargetTime = 10.6;
    sched->PrepareFrame(ctx);
    CommitDecision d3 = sched->TryCommit(h);
    Expect(d3.action == CommitAction::BindNewLease &&
           d3.diagnostic.code == DiagnosticCodes::StaleFrameUsed &&
           d3.generation == 3,
           "live stale frame accepted within tolerance");
    // Same generation/target: no change.
    sched->PrepareFrame(ctx);
    Expect(sched->TryCommit(h).action == CommitAction::NoChange,
           "live same generation no change after stale bind");
    sched->UnregisterConsumer(h);

    // Beyond stale budget: fallback/no bind.
    auto live2Base = registry->ResolveSource(
        SourceOpenRequest{ SourceKey{ SyntheticProviderNames::LiveCamera,
                                      "cam1", "feed" }, "", {}, GpuBackend::Unknown },
        &diag);
    auto live2 = std::dynamic_pointer_cast<LiveCameraSource>(live2Base);
    Expect(bool(live2), "resolve second live camera");
    if (live2) {
        live2->PushFrame(10.0, 8);
        auto sched2 = CreateDynamicTextureScheduler();
        FallbackConfig fb;
        fb.allowStale = true;
        fb.maxStaleSeconds = 0.25;
        ConsumerHandleId h2 = sched2->RegisterConsumer(
            live2->GetKey(), live2, PlaneMaskFromRole(PlaneRole::Color), 0, fb);
        FrameContext ctx2;
        ctx2.defaultTargetTime = 11.0;
        sched2->PrepareFrame(ctx2);
        CommitDecision far = sched2->TryCommit(h2);
        Expect(far.action == CommitAction::ShowFallback,
               "live frame beyond stale budget falls back");
        sched2->UnregisterConsumer(h2);
    }

    // Notification enqueue drain into scheduler: push increments generation.
    live->PushFrame(10.2, 5);
    Expect(live->GetFrameGeneration() == 4, "live generation increments");
}

void TestMultiPlaneAndAsyncProviders()
{
    auto registry = CreateDynamicTextureRegistry();
    RegisterSyntheticProviders(*registry);

    SourceOpenRequest mpReq;
    mpReq.key = SourceKey{ SyntheticProviderNames::MultiPlane, "mp0", "main" };
    mpReq.parameters["width"] = 8;
    mpReq.parameters["height"] = 8;
    mpReq.parameters["fps"] = 24.0;
    Diagnostic diag;
    auto mpBase = registry->ResolveSource(mpReq, &diag);
    Expect(bool(mpBase) && diag.code.empty(), "resolve multipane provider");
    if (mpBase) {
        auto caps = mpBase->GetCapabilities();
        Expect(caps.planes == (PlaneMaskFromRole(PlaneRole::Color) |
                               PlaneMaskFromRole(PlaneRole::Alpha) |
                               PlaneMaskFromRole(PlaneRole::Depth)),
               "multipane caps roles");
        auto sched = CreateDynamicTextureScheduler();
        ConsumerHandleId h = sched->RegisterConsumer(
            mpReq.key, mpBase,
            PlaneMaskFromRole(PlaneRole::Color),
            PlaneMaskFromRole(PlaneRole::Alpha) |
                PlaneMaskFromRole(PlaneRole::Depth));
        FrameContext ctx;
        ctx.defaultTargetTime = 0.0;
        sched->PrepareFrame(ctx);
        CommitDecision d = sched->TryCommit(h);
        Expect(d.action == CommitAction::BindNewLease && d.HasLease(),
               "multipane bind");
        Expect(d.HasLease() && d.lease->HasPlane(PlaneRole::Color) &&
               d.lease->HasPlane(PlaneRole::Alpha) &&
               d.lease->HasPlane(PlaneRole::Depth),
               "multipane lease carries all roles");
        if (d.HasLease()) {
            const auto *alpha = d.lease->FindPlane(PlaneRole::Alpha);
            const auto *depth = d.lease->FindPlane(PlaneRole::Depth);
            const auto *acpu =
                alpha ? std::get_if<CpuTexturePayload>(&alpha->data) : nullptr;
            const auto *dcpu =
                depth ? std::get_if<CpuTexturePayload>(&depth->data) : nullptr;
            Expect(acpu && acpu->byteSize == 64u &&
                   dcpu && dcpu->byteSize == 64u,
                   "multipane single-channel plane sizes");
        }
        ctx.defaultTargetTime = 1.0 / 24.0;
        sched->PrepareFrame(ctx);
        CommitDecision d2 = sched->TryCommit(h);
        Expect(d2.action == CommitAction::BindNewLease && d2.generation == 2,
               "multipane next frame generation");
        sched->UnregisterConsumer(h);
    }

    SourceOpenRequest asyncReq;
    asyncReq.key = SourceKey{ SyntheticProviderNames::Async, "async0", "main" };
    asyncReq.parameters["width"] = 8;
    asyncReq.parameters["height"] = 8;
    asyncReq.parameters["fps"] = 24.0;
    diag = Diagnostic();
    auto asyncBase = registry->ResolveSource(asyncReq, &diag);
    Expect(bool(asyncBase) && diag.code.empty(), "resolve async provider");
    auto asyncSource = std::dynamic_pointer_cast<AsyncProceduralSource>(asyncBase);
    Expect(bool(asyncSource), "async source concrete type");
    if (asyncSource) {
        auto sched = CreateDynamicTextureScheduler();
        ConsumerHandleId h = sched->RegisterConsumer(
            asyncReq.key, asyncSource, PlaneMaskFromRole(PlaneRole::Color), 0);
        FrameContext ctx;
        ctx.defaultTargetTime = 0.0;
        sched->PrepareFrame(ctx);
        Expect(asyncSource->PrefetchCount() >= 1, "async prefetch issued");
        Expect(asyncSource->IsPending(), "async pending after prefetch");
        CommitDecision pendingDecision = sched->TryCommit(h);
        Expect(pendingDecision.action == CommitAction::ShowFallback,
               "async initial pending shows fallback");

        asyncSource->CompletePendingFrame();
        sched->PrepareFrame(ctx);
        CommitDecision ready = sched->TryCommit(h);
        Expect(ready.action == CommitAction::BindNewLease &&
               ready.generation == 1 && ready.HasLease(),
               "async completed frame binds");
        if (ready.HasLease()) {
            const PlanePayload *plane = ready.lease->FindPlane(PlaneRole::Color);
            Expect(plane && plane->IsGpu() &&
                   plane->completion.kind == CompletionKind::NativeFence &&
                   plane->completion.backend == GpuBackend::Hgi &&
                   plane->completion.handle != 0,
                   "async fake GPU payload/fence");
            const GpuTexturePayload *gpu =
                plane ? std::get_if<GpuTexturePayload>(&plane->data) : nullptr;
            Expect(gpu && gpu->zeroCopy && gpu->handles.size() == 1 &&
                   gpu->handleType == TfToken("SyntheticGpuTexture"),
                   "async fake GPU zero-copy payload");
        }

        // Next target pending -> hold previous; complete -> new generation.
        ctx.defaultTargetTime = 1.0 / 24.0;
        sched->PrepareFrame(ctx);
        Expect(asyncSource->IsPending(), "async second frame pending");
        CommitDecision hold = sched->TryCommit(h);
        Expect(hold.action == CommitAction::HoldPrevious,
               "async pending holds previous");
        asyncSource->CompletePendingFrame();
        sched->PrepareFrame(ctx);
        CommitDecision next = sched->TryCommit(h);
        Expect(next.action == CommitAction::BindNewLease && next.generation == 2,
               "async second frame binds after completion");
        sched->NotifyLeaseComplete(h);
        Expect(sched->GetStats().leasesOutstanding == 1,
               "async old lease retired after completion");

        asyncSource->Fail("simulated decoder loss");
        sched->PrepareFrame(ctx);
        CommitDecision fail = sched->TryCommit(h);
        Expect(fail.action == CommitAction::HoldPrevious &&
               fail.diagnostic.code == DiagnosticCodes::SourceFailed,
               "async failed source holds with diagnostic");
        sched->UnregisterConsumer(h);
    }
}

} // namespace

int main()
{
    TestRegistryAndTimecodeFormatting();
    TestTimecodeSourceWithScheduler();
    TestPatternAndImageSequenceProviders();
    TestLiveCameraProvider();
    TestMultiPlaneAndAsyncProviders();

    if (g_failures != 0) {
        std::fprintf(stderr, "synthetic providers smoke: %d/%d checks FAILED\n",
                     g_failures, g_checks);
        return 1;
    }
    std::printf("synthetic providers smoke: OK (%d checks)\n", g_checks);
    return 0;
}
