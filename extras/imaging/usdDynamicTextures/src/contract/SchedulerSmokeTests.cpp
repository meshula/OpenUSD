//
// Copyright 2026
//
// Deterministic scheduler/readiness/generation unit smoke tests (no GPU).
#include "usdDynamicTextures/DynamicTextureContract.h"
#include "usdDynamicTextures/DynamicTextureScheduler.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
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

class CountingLeaseToken final : public LeaseReleaseToken
{
public:
    explicit CountingLeaseToken(std::shared_ptr<int> counter)
        : _counter(std::move(counter))
    {
    }
    void Release() noexcept override
    {
        if (_counter) {
            ++(*_counter);
        }
    }
private:
    std::shared_ptr<int> _counter;
};

PlanePayload MakeCpuPlane(
    PlaneRole role, const std::shared_ptr<int> &lifetimeAnchor)
{
    PlanePayload payload;
    payload.descriptor.role = role;
    payload.descriptor.format.layout = PlaneLayout::FourChannel;
    payload.descriptor.format.dataType = PlaneDataType::UNorm8;
    payload.descriptor.format.channelCount = 4;
    payload.descriptor.format.bitDepth = 8;
    payload.descriptor.dimensions = GfVec2i(2, 2);

    static const uint8_t pixels[2 * 2 * 4] = {
        255, 0, 0, 255, 0, 255, 0, 255,
        0, 0, 255, 255, 255, 255, 0, 255
    };
    CpuTexturePayload cpu;
    cpu.owner = lifetimeAnchor;
    cpu.data = pixels;
    cpu.byteSize = sizeof(pixels);
    cpu.rowStrideBytes = 2 * 4;
    payload.data = cpu;
    payload.completion.kind = CompletionKind::Immediate;
    return payload;
}

class FakeSource final : public DynamicTextureSource
{
public:
    FakeSource()
        : _anchor(std::make_shared<int>(1))
        , _releases(std::make_shared<int>(0))
    {
        key = SourceKey{ "fake", "clip", "use" };
        capabilities.kind = SourceKind::FileVideo;
        capabilities.seekable = true;
        capabilities.deterministic = true;
        capabilities.realtime = false;
        capabilities.latestFrameOnly = false;
        capabilities.nominalFrameRate = 24.0;
        capabilities.planes = PlaneMaskFromRole(PlaneRole::Color);
    }

    SourceKey GetKey() const override { return key; }
    SourceCapabilities GetCapabilities() const override { return capabilities; }
    TimingHints GetTimingHints() const override { return hints; }

    void SetReady(
        double frameTime,
        uint64_t generation,
        std::vector<PlaneRole> roles = { PlaneRole::Color })
    {
        readiness = Readiness();
        readiness.state = ReadinessState::Ready;
        readiness.frameTime = frameTime;
        MediaRange range;
        range.start = frameTime - 0.5;
        range.end = frameTime + 0.5;
        readiness.validRange = range;
        readiness.generation = generation;
        leaseRoles = std::move(roles);
        PlaneMask mask = 0;
        for (PlaneRole r : leaseRoles) {
            mask |= PlaneMaskFromRole(r);
        }
        capabilities.planes = mask;
    }

    void SetPending()
    {
        readiness = Readiness();
        readiness.state = ReadinessState::Pending;
    }

    void SetStale(double frameTime, uint64_t generation)
    {
        readiness = Readiness();
        readiness.state = ReadinessState::Stale;
        readiness.frameTime = frameTime;
        MediaRange range;
        range.start = frameTime - 0.5;
        range.end = frameTime + 0.5;
        readiness.validRange = range;
        readiness.generation = generation;
        leaseRoles = { PlaneRole::Color };
        capabilities.planes = PlaneMaskFromRole(PlaneRole::Color);
    }

    Readiness GetReadiness(double, const MediaRange &) const override
    {
        return readiness;
    }

    void Prefetch(const AcquireRequest &request) override
    {
        ++prefetchCalls;
        prefetchTargets.push_back(request.targetTime);
        prefetchUrgencies.push_back(request.urgency);
    }

    Readiness TryAcquire(
        const AcquireRequest &request,
        FrameLease *outLease) override
    {
        ++tryAcquireCalls;
        Readiness result = readiness;
        if (!outLease) {
            return result;
        }
        if (readiness.state != ReadinessState::Ready &&
            readiness.state != ReadinessState::Stale) {
            return result;
        }
        if (!readiness.frameTime || !readiness.validRange) {
            return result;
        }
        FrameLease lease;
        lease.sourceKey = key;
        lease.frameTime = *readiness.frameTime;
        lease.validRange = *readiness.validRange;
        lease.generation = readiness.generation > 0 ? readiness.generation : 1;
        if (overrideGeneration != 0) {
            lease.generation = overrideGeneration;
        }
        for (PlaneRole role : leaseRoles) {
            lease.planes.push_back(MakeCpuPlane(role, _anchor));
        }
        // Keep a non-owning release counter alive with the lease token.
        lease.releaseToken = std::make_shared<CountingLeaseToken>(_releases);
        *outLease = std::move(lease);
        (void)request;
        return result;
    }

    SubscriptionId Subscribe(ReadinessCallback cb) override
    {
        ++subscribeCalls;
        callback = std::move(cb);
        return ++nextSubscription;
    }

    void Unsubscribe(SubscriptionId) override
    {
        ++unsubscribeCalls;
        callback = nullptr;
    }

    void Flush(double newestTarget) override
    {
        ++flushCalls;
        lastFlushTarget = newestTarget;
    }

    void Emit(const Readiness &r)
    {
        if (callback) {
            callback(r);
        }
    }

    int ReleaseCount() const { return *_releases; }
    int OutstandingLeaseTokens() const
    {
        // Not authoritative; scheduler stats are used for lease accounting.
        return *_releases;
    }

    SourceKey key;
    SourceCapabilities capabilities;
    TimingHints hints;
    Readiness readiness;
    std::vector<PlaneRole> leaseRoles{ PlaneRole::Color };
    uint64_t overrideGeneration = 0;

    int tryAcquireCalls = 0;
    int prefetchCalls = 0;
    int flushCalls = 0;
    int subscribeCalls = 0;
    int unsubscribeCalls = 0;
    double lastFlushTarget = 0.0;
    std::vector<double> prefetchTargets;
    std::vector<RequestUrgency> prefetchUrgencies;

private:
    std::shared_ptr<int> _anchor;
    std::shared_ptr<int> _releases;
    ReadinessCallback callback;
    SubscriptionId nextSubscription = 0;
};

FrameContext PausedContext(double target, double now = 0.0)
{
    FrameContext ctx;
    ctx.nowSeconds = now;
    ctx.defaultTargetTime = target;
    ctx.playing = false;
    ctx.playbackRate = 1.0;
    return ctx;
}

FrameContext PlayingContext(double target, double now = 0.0)
{
    FrameContext ctx = PausedContext(target, now);
    ctx.playing = true;
    return ctx;
}

void TestBindNoChangeAndRetirement()
{
    auto sched = CreateDynamicTextureScheduler();
    auto src = std::make_shared<FakeSource>();
    src->SetReady(0.0, 1);
    ConsumerHandleId handle = sched->RegisterConsumer(
        src->key, src, PlaneMaskFromRole(PlaneRole::Color), 0);
    Expect(handle != 0, "register handle");
    Expect(src->subscribeCalls == 1, "register subscribes source");

    FrameContext ctx = PausedContext(0.0);
    sched->PrepareFrame(ctx);
    CommitDecision d = sched->TryCommit(handle);
    Expect(d.action == CommitAction::BindNewLease, "first ready binds");
    Expect(d.HasLease(), "bind decision has lease");
    Expect(d.generation == 1, "first generation");
    Expect(src->ReleaseCount() == 0, "no lease released on bind");
    SchedulerStats stats = sched->GetStats();
    Expect(stats.bindNewLeaseCount == 1, "bind stats");
    Expect(stats.leasesAcquired == 1 && stats.leasesOutstanding == 1,
           "lease outstanding after bind");

    // Same target/generation: no dirty, no extra acquisition.
    sched->PrepareFrame(ctx);
    CommitDecision d2 = sched->TryCommit(handle);
    Expect(d2.action == CommitAction::NoChange, "same generation no change");
    Expect(!d2.HasLease(), "no lease for no-change");
    Expect(src->tryAcquireCalls == 1, "no redundant TryAcquire on same gen");
    Expect(sched->GetStats().bindNewLeaseCount == 1, "bind count unchanged");

    // New generation retires old lease until NotifyLeaseComplete.
    src->SetReady(24.0, 2);
    FrameContext ctx2 = PausedContext(24.0);
    sched->PrepareFrame(ctx2);
    Expect(src->flushCalls == 1, "target jump calls source Flush");
    CommitDecision d3 = sched->TryCommit(handle);
    Expect(d3.action == CommitAction::BindNewLease, "new generation binds");
    Expect(d3.generation == 2, "new generation value");
    Expect(src->ReleaseCount() == 0, "old lease not released before completion");
    Expect(sched->GetStats().leasesOutstanding == 2,
           "old and new lease outstanding before completion");

    sched->NotifyLeaseComplete(handle);
    Expect(src->ReleaseCount() == 1, "old lease released on completion");
    Expect(sched->GetStats().leasesOutstanding == 1,
           "one lease outstanding after completion");

    sched->UnregisterConsumer(handle);
    Expect(src->ReleaseCount() == 2, "committed lease released on unregister");
    Expect(sched->GetStats().leasesOutstanding == 0, "no outstanding leases");
    Expect(src->unsubscribeCalls == 1, "last consumer unsubscribes");
}

void TestPendingHoldAndRecovery()
{
    auto sched = CreateDynamicTextureScheduler();
    auto src = std::make_shared<FakeSource>();
    src->SetReady(0.0, 1);
    ConsumerHandleId handle = sched->RegisterConsumer(
        src->key, src, PlaneMaskFromRole(PlaneRole::Color), 0);
    FrameContext ctx = PausedContext(0.0);
    sched->PrepareFrame(ctx);
    Expect(sched->TryCommit(handle).action == CommitAction::BindNewLease,
           "hold test initial bind");

    src->SetPending();
    sched->PrepareFrame(ctx);
    CommitDecision hold = sched->TryCommit(handle);
    Expect(hold.action == CommitAction::HoldPrevious, "pending holds previous");
    Expect(!hold.HasLease(), "hold returns no new lease");
    Expect(src->ReleaseCount() == 0, "held lease stays alive");
    Expect(sched->GetStats().holdPreviousCount == 1, "hold count on transition");
    sched->PrepareFrame(ctx);
    Expect(sched->TryCommit(handle).action == CommitAction::HoldPrevious,
           "pending continues to hold");
    Expect(sched->GetStats().holdPreviousCount == 1,
           "hold count not incremented every poll");

    src->SetReady(0.0, 2);
    sched->PrepareFrame(ctx);
    CommitDecision recover = sched->TryCommit(handle);
    Expect(recover.action == CommitAction::BindNewLease, "recovery binds next gen");
    Expect(recover.generation == 2, "recovery generation");
    sched->NotifyLeaseComplete(handle);
    Expect(src->ReleaseCount() == 1, "old lease released after recovery complete");
    sched->UnregisterConsumer(handle);
}

void TestFirstPendingFallback()
{
    auto sched = CreateDynamicTextureScheduler();
    auto src = std::make_shared<FakeSource>();
    src->SetPending();
    ConsumerHandleId handle = sched->RegisterConsumer(
        src->key, src, PlaneMaskFromRole(PlaneRole::Color), 0);
    FrameContext ctx = PausedContext(0.0);
    sched->PrepareFrame(ctx);
    CommitDecision d = sched->TryCommit(handle);
    Expect(d.action == CommitAction::ShowFallback, "first pending shows fallback");
    Expect(d.diagnostic.code == DiagnosticCodes::FallbackUsed,
           "fallback diagnostic code");
    Expect(sched->GetStats().fallbackUsedCount == 1, "fallback used counter");
    sched->PrepareFrame(ctx);
    Expect(sched->TryCommit(handle).action == CommitAction::NoChange,
           "fallback already visible is no change");
    Expect(sched->GetStats().fallbackUsedCount == 1, "fallback counted once");

    src->SetReady(0.0, 1);
    sched->PrepareFrame(ctx);
    CommitDecision ready = sched->TryCommit(handle);
    Expect(ready.action == CommitAction::BindNewLease, "ready after fallback binds");
    Expect(ready.generation == 1, "fallback->ready generation");
    sched->UnregisterConsumer(handle);
}

void TestHoldThenFallbackTimeout()
{
    auto sched = CreateDynamicTextureScheduler();
    auto src = std::make_shared<FakeSource>();
    src->SetReady(0.0, 1);
    FallbackConfig fallback;
    fallback.policy = FallbackPolicy::HoldThenFallback;
    fallback.fallbackAfterSeconds = 0.5;
    ConsumerHandleId handle = sched->RegisterConsumer(
        src->key, src, PlaneMaskFromRole(PlaneRole::Color), 0, fallback);
    FrameContext ctx = PausedContext(0.0, 0.0);
    sched->PrepareFrame(ctx);
    Expect(sched->TryCommit(handle).action == CommitAction::BindNewLease,
           "timeout test bind");

    src->SetPending();
    FrameContext later = PausedContext(0.0, 10.0);
    sched->PrepareFrame(later);
    Expect(sched->TryCommit(handle).action == CommitAction::HoldPrevious,
           "hold before timeout");
    FrameContext afterTimeout = PausedContext(0.0, 10.6);
    sched->PrepareFrame(afterTimeout);
    CommitDecision fallbackDecision = sched->TryCommit(handle);
    Expect(fallbackDecision.action == CommitAction::ShowFallback,
           "fallback after timeout");
    Expect(sched->GetStats().fallbackUsedCount == 1, "timeout fallback counted");
    sched->NotifyLeaseComplete(handle);
    Expect(src->ReleaseCount() == 1, "retired lease released after timeout fallback");
    sched->UnregisterConsumer(handle);
    Expect(src->ReleaseCount() == 1, "no committed lease after fallback");
}

void TestFallbackImmediately()
{
    auto sched = CreateDynamicTextureScheduler();
    auto src = std::make_shared<FakeSource>();
    src->SetReady(0.0, 1);
    FallbackConfig fallback;
    fallback.policy = FallbackPolicy::FallbackImmediately;
    ConsumerHandleId handle = sched->RegisterConsumer(
        src->key, src, PlaneMaskFromRole(PlaneRole::Color), 0, fallback);
    FrameContext ctx = PausedContext(0.0);
    sched->PrepareFrame(ctx);
    Expect(sched->TryCommit(handle).action == CommitAction::BindNewLease,
           "fallback-immediate bind");
    src->SetPending();
    sched->PrepareFrame(ctx);
    CommitDecision d = sched->TryCommit(handle);
    Expect(d.action == CommitAction::ShowFallback,
           "fallback immediate does not hold");
    sched->NotifyLeaseComplete(handle);
    Expect(src->ReleaseCount() == 1, "fallback immediate retires old lease");
    sched->UnregisterConsumer(handle);
}

void TestFailPolicy()
{
    auto sched = CreateDynamicTextureScheduler();
    auto src = std::make_shared<FakeSource>();
    src->SetPending();
    FallbackConfig fallback;
    fallback.policy = FallbackPolicy::Fail;
    ConsumerHandleId handle = sched->RegisterConsumer(
        src->key, src, PlaneMaskFromRole(PlaneRole::Color), 0, fallback);
    FrameContext ctx = PausedContext(0.0);
    sched->PrepareFrame(ctx);
    CommitDecision d = sched->TryCommit(handle);
    Expect(d.action == CommitAction::Failed, "fail policy returns Failed");
    Expect(d.diagnostic.code == DiagnosticCodes::SourceFailed,
           "fail policy diagnostic");
    sched->PrepareFrame(ctx);
    Expect(sched->TryCommit(handle).action == CommitAction::NoChange,
           "failed once then no change");
    sched->UnregisterConsumer(handle);
}

void TestPrefetchHintsAndBudget()
{
    auto src = std::make_shared<FakeSource>();
    src->SetPending();
    src->hints.latency.minSeconds = 0.02;
    src->hints.latency.typicalSeconds = 0.05;
    src->hints.latency.maxSeconds = 0.1;
    src->hints.preroll.frames = 4; // 4/24 = 0.1667
    src->hints.preferredLookaheadSeconds = 0.2;
    src->hints.seekLatencySeconds = 0.05;

    SchedulerConfig config;
    config.maxInFlightRequests = 1;
    auto sched = CreateDynamicTextureScheduler(config);
    ConsumerHandleId handle = sched->RegisterConsumer(
        src->key, src, PlaneMaskFromRole(PlaneRole::Color), 0);

    FrameContext ctx = PlayingContext(0.0, 0.0);
    sched->PrepareFrame(ctx);
    SchedulerStats stats = sched->GetStats();
    Expect(src->prefetchCalls >= 1, "prefetch issued");
    Expect(!src->prefetchTargets.empty() && src->prefetchTargets[0] == 0.0,
           "current target prefetched");
    Expect(stats.requestsDropped >= 1,
           "budget drops lower-urgency future prefetch");
    Expect(src->prefetchUrgencies[0] == RequestUrgency::RenderCritical,
           "current prefetch is RenderCritical");

    src->SetReady(0.0, 1);
    sched->PrepareFrame(PlayingContext(0.0, 0.1));
    CommitDecision bind = sched->TryCommit(handle);
    Expect(bind.action == CommitAction::BindNewLease, "bind after prefetch");
    Expect(sched->GetStats().requestsCoalesced >= 1,
           "same-target prefetch coalesces");

    // After bind, next playing frame should prefetch future lookahead target.
    sched->PrepareFrame(PlayingContext(0.0, 0.2));
    bool sawFuture = false;
    for (double t : src->prefetchTargets) {
        if (std::fabs(t - 0.2) < 1e-6) {
            sawFuture = true;
        }
    }
    Expect(sawFuture, "future lookahead target prefetched");
    Expect(sched->GetStats().prefetchIssued >= 2, "prefetch issued counter");

    // Preroll miss: pending source not ready past expected seek+lead window.
    auto src2 = std::make_shared<FakeSource>();
    src2->key.useId = "preroll";
    src2->SetPending();
    src2->hints.latency.minSeconds = 0.02;
    src2->hints.latency.typicalSeconds = 0.05;
    src2->hints.latency.maxSeconds = 0.1;
    src2->hints.preroll.frames = 4;
    src2->hints.seekLatencySeconds = 0.05;
    auto sched2 = CreateDynamicTextureScheduler();
    ConsumerHandleId h2 = sched2->RegisterConsumer(
        src2->key, src2, PlaneMaskFromRole(PlaneRole::Color), 0);
    sched2->PrepareFrame(PausedContext(0.0, 0.0));
    sched2->PrepareFrame(PausedContext(0.0, 1.0));
    Expect(sched2->GetStats().prerollMissCount == 1, "preroll miss detected");
    // Late frame on render deadline while falling back.
    FrameContext lateCtx = PausedContext(0.0, 1.0);
    lateCtx.frameDeadlineSecondsFromNow = 0.0;
    sched2->PrepareFrame(lateCtx);
    CommitDecision lateDecision = sched2->TryCommit(h2);
    Expect(lateDecision.action == CommitAction::ShowFallback,
           "late pending shows fallback");
    Expect(sched2->GetStats().lateFrameCount == 1, "late frame counted");
    sched2->UnregisterConsumer(h2);
    sched->UnregisterConsumer(handle);
}

void TestStaleLivePolicy()
{
    auto src = std::make_shared<FakeSource>();
    src->capabilities.kind = SourceKind::LiveCamera;
    src->capabilities.seekable = false;
    src->capabilities.deterministic = false;
    src->capabilities.realtime = true;
    src->capabilities.latestFrameOnly = true;
    src->capabilities.staleToleranceSeconds = 1.0;
    src->SetStale(9.5, 1);

    FallbackConfig fallback;
    fallback.allowStale = true;
    fallback.maxStaleSeconds = 1.0;
    auto sched = CreateDynamicTextureScheduler();
    ConsumerHandleId handle = sched->RegisterConsumer(
        src->key, src, PlaneMaskFromRole(PlaneRole::Color), 0, fallback);
    FrameContext ctx = PausedContext(10.0, 0.0);
    sched->PrepareFrame(ctx);
    CommitDecision d = sched->TryCommit(handle);
    Expect(d.action == CommitAction::BindNewLease, "live stale accepted within budget");
    Expect(d.diagnostic.code == DiagnosticCodes::StaleFrameUsed,
           "stale diagnostic");
    Expect(sched->GetStats().staleFrameUsedCount == 1, "stale counter");
    Expect(d.HasLease() && std::fabs(d.lease->frameTime - 9.5) < 1e-9,
           "stale lease frame time");

    // Same stale frame outside budget -> fallback, not bind.
    auto src2 = std::make_shared<FakeSource>();
    src2->key.useId = "stale-far";
    src2->capabilities.kind = SourceKind::LiveCamera;
    src2->capabilities.seekable = false;
    src2->capabilities.deterministic = false;
    src2->capabilities.realtime = true;
    src2->capabilities.latestFrameOnly = true;
    src2->capabilities.staleToleranceSeconds = 1.0;
    src2->SetStale(8.0, 1);
    auto sched2 = CreateDynamicTextureScheduler();
    ConsumerHandleId h2 = sched2->RegisterConsumer(
        src2->key, src2, PlaneMaskFromRole(PlaneRole::Color), 0, fallback);
    sched2->PrepareFrame(PausedContext(10.0, 0.0));
    Expect(sched2->TryCommit(h2).action == CommitAction::ShowFallback,
           "stale beyond budget falls back");

    // allowStale=false rejects stale.
    auto src3 = std::make_shared<FakeSource>();
    src3->key.useId = "stale-disabled";
    src3->capabilities.kind = SourceKind::LiveCamera;
    src3->capabilities.seekable = false;
    src3->capabilities.deterministic = false;
    src3->capabilities.realtime = true;
    src3->capabilities.latestFrameOnly = true;
    src3->capabilities.staleToleranceSeconds = 1.0;
    src3->SetStale(9.5, 1);
    FallbackConfig noStale;
    noStale.allowStale = false;
    auto sched3 = CreateDynamicTextureScheduler();
    ConsumerHandleId h3 = sched3->RegisterConsumer(
        src3->key, src3, PlaneMaskFromRole(PlaneRole::Color), 0, noStale);
    sched3->PrepareFrame(PausedContext(10.0, 0.0));
    Expect(sched3->TryCommit(h3).action == CommitAction::ShowFallback,
           "stale disallowed falls back");

    sched->UnregisterConsumer(handle);
    sched2->UnregisterConsumer(h2);
    sched3->UnregisterConsumer(h3);
}

void TestMultiPlaneRequiredOptional()
{
    // Color only lease satisfies Color required + Depth optional.
    auto src = std::make_shared<FakeSource>();
    src->SetReady(0.0, 1, { PlaneRole::Color });
    auto sched = CreateDynamicTextureScheduler();
    ConsumerHandleId handle = sched->RegisterConsumer(
        src->key, src, PlaneMaskFromRole(PlaneRole::Color),
        PlaneMaskFromRole(PlaneRole::Depth));
    FrameContext ctx = PausedContext(0.0);
    sched->PrepareFrame(ctx);
    CommitDecision d = sched->TryCommit(handle);
    Expect(d.action == CommitAction::BindNewLease, "color-only satisfies required color");
    Expect(d.HasLease() && d.lease->HasPlane(PlaneRole::Color) &&
           !d.lease->HasPlane(PlaneRole::Depth),
           "optional depth absent in lease");
    sched->UnregisterConsumer(handle);

    // Missing required depth: source claims depth capability but lease lacks it.
    auto src2 = std::make_shared<FakeSource>();
    src2->key.useId = "missing-required";
    src2->SetReady(0.0, 1, { PlaneRole::Color });
    src2->capabilities.planes = PlaneMaskFromRole(PlaneRole::Color) |
                                PlaneMaskFromRole(PlaneRole::Depth);
    auto sched2 = CreateDynamicTextureScheduler();
    ConsumerHandleId h2 = sched2->RegisterConsumer(
        src2->key, src2, PlaneMaskFromRole(PlaneRole::Color) |
                        PlaneMaskFromRole(PlaneRole::Depth), 0);
    sched2->PrepareFrame(ctx);
    CommitDecision d2 = sched2->TryCommit(h2);
    Expect(d2.action == CommitAction::ShowFallback,
           "missing required plane rejects lease");
    Expect(d2.diagnostic.code == DiagnosticCodes::UnsupportedPlane,
           "missing required plane diagnostic");
    Expect(src2->ReleaseCount() == 1, "rejected lease released immediately");
    Expect(sched2->GetStats().leasesOutstanding == 0,
           "rejected lease not outstanding");
    sched2->UnregisterConsumer(h2);
}

void TestMultiViewIsolationAndCallbacks()
{
    auto src1 = std::make_shared<FakeSource>();
    auto src2 = std::make_shared<FakeSource>();
    src2->key.useId = "view2";
    src1->SetReady(0.0, 1);
    src2->SetReady(24.0, 7);
    auto s1 = CreateDynamicTextureScheduler();
    auto s2 = CreateDynamicTextureScheduler();
    ConsumerHandleId h1 = s1->RegisterConsumer(
        src1->key, src1, PlaneMaskFromRole(PlaneRole::Color), 0);
    ConsumerHandleId h2 = s2->RegisterConsumer(
        src2->key, src2, PlaneMaskFromRole(PlaneRole::Color), 0);
    s1->PrepareFrame(PausedContext(0.0));
    s2->PrepareFrame(PausedContext(24.0));
    CommitDecision d1 = s1->TryCommit(h1);
    CommitDecision d2 = s2->TryCommit(h2);
    Expect(d1.action == CommitAction::BindNewLease && d1.generation == 1,
           "view1 generation independent");
    Expect(d2.action == CommitAction::BindNewLease && d2.generation == 7,
           "view2 generation independent");
    Expect(d1.HasLease() && d2.HasLease(), "both views hold leases");
    Expect(std::fabs(d1.lease->frameTime - 0.0) < 1e-9 &&
           std::fabs(d2.lease->frameTime - 24.0) < 1e-9,
           "multi-view frame times independent");

    // Readiness callback enqueue/drain smoke (generation change after callback).
    src1->SetReady(0.0, 2);
    Readiness notify;
    notify.state = ReadinessState::Ready;
    notify.frameTime = 0.0;
    notify.validRange = MediaRange{ -0.5, 0.5 };
    notify.generation = 2;
    src1->Emit(notify);
    s1->PrepareFrame(PausedContext(0.0, 0.1));
    CommitDecision d1b = s1->TryCommit(h1);
    Expect(d1b.action == CommitAction::BindNewLease && d1b.generation == 2,
           "callback readiness visible on next scheduler tick");
    s1->NotifyLeaseComplete(h1);
    Expect(src1->ReleaseCount() == 1, "callback view old lease retired");

    s1->UnregisterConsumer(h1);
    s2->UnregisterConsumer(h2);
    Expect(s1->GetStats().leasesOutstanding == 0 &&
           s2->GetStats().leasesOutstanding == 0,
           "multi-view leases fully released");
}

void TestFlushAndEpoch()
{
    auto src = std::make_shared<FakeSource>();
    src->SetPending();
    auto sched = CreateDynamicTextureScheduler();
    ConsumerHandleId handle = sched->RegisterConsumer(
        src->key, src, PlaneMaskFromRole(PlaneRole::Color), 0);
    FrameContext ctx = PlayingContext(0.0, 0.0);
    sched->PrepareFrame(ctx);
    const uint64_t prefetchBefore = sched->GetStats().prefetchIssued;
    const uint64_t droppedBefore = sched->GetStats().requestsDropped;
    sched->Flush(handle);
    Expect(src->flushCalls == 1, "explicit flush calls source Flush");
    Expect(sched->GetStats().requestsDropped >= droppedBefore + 1,
           "explicit flush drops pending requests");

    // Target jump also flushes and coalesces obsolete pending work.
    FrameContext jump = PlayingContext(10.0, 0.1);
    sched->PrepareFrame(jump);
    Expect(src->flushCalls == 2, "target jump calls source Flush");
    Expect(std::fabs(src->lastFlushTarget - 10.0) < 1e-9,
           "flush target newest");
    Expect(sched->GetStats().prefetchIssued >= prefetchBefore,
           "prefetch count monotonic");
    sched->UnregisterConsumer(handle);
}

} // namespace

int main()
{
    TestBindNoChangeAndRetirement();
    TestPendingHoldAndRecovery();
    TestFirstPendingFallback();
    TestHoldThenFallbackTimeout();
    TestFallbackImmediately();
    TestFailPolicy();
    TestPrefetchHintsAndBudget();
    TestStaleLivePolicy();
    TestMultiPlaneRequiredOptional();
    TestMultiViewIsolationAndCallbacks();
    TestFlushAndEpoch();

    if (g_failures != 0) {
        std::fprintf(stderr, "scheduler smoke: %d/%d checks FAILED\n",
                     g_failures, g_checks);
        return 1;
    }
    std::printf("scheduler smoke: OK (%d checks)\n", g_checks);
    return 0;
}
