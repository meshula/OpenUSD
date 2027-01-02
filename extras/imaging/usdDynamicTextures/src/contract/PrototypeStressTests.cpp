//
// Copyright 2026
//
// Prototype stress/regression tests: composite multi-plane sources, rapid
// scrub/backpressure, lease lifetime accounting, threaded callbacks, and
// stock hdSt static UV/UDIM/Ptex/dynamic UV regressions.
#include "usdDynamicTextures/CompositeTextureSource.h"
#include "usdDynamicTextures/HdStSession.h"
#include "usdDynamicTextures/SyntheticProviders.h"

#include "pxr/imaging/hdSt/dynamicUvTextureImplementation.h"
#include "pxr/imaging/hdSt/dynamicUvTextureObject.h"
#include "pxr/imaging/hdSt/materialNetwork.h"
#include "pxr/imaging/hdSt/resourceRegistry.h"
#include "pxr/imaging/hdSt/subtextureIdentifier.h"
#include "pxr/imaging/hdSt/textureCpuData.h"
#include "pxr/imaging/hdSt/textureHandle.h"
#include "pxr/imaging/hdSt/textureHandleRegistry.h"
#include "pxr/imaging/hdSt/textureIdentifier.h"
#include "pxr/imaging/hdSt/textureObject.h"

#include "pxr/imaging/hd/material.h"
#include "pxr/imaging/hd/tokens.h"
#include "pxr/imaging/hgi/hgi.h"
#include "pxr/imaging/hgi/texture.h"
#include "pxr/base/gf/vec2i.h"
#include "pxr/base/gf/vec3i.h"
#include "pxr/base/tf/errorMark.h"
#include "pxr/base/tf/hash.h"
#include "pxr/base/tf/token.h"
#include "pxr/base/vt/value.h"
#include "pxr/usd/sdf/path.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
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

class CountingToken final : public LeaseReleaseToken
{
public:
    explicit CountingToken(std::shared_ptr<int> counter)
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

PlanePayload MakePlane(PlaneRole role, const std::shared_ptr<int> &anchor)
{
    PlanePayload payload;
    payload.descriptor.role = role;
    payload.descriptor.format.layout =
        role == PlaneRole::Color ? PlaneLayout::FourChannel
                                 : PlaneLayout::SingleChannel;
    payload.descriptor.format.dataType = PlaneDataType::UNorm8;
    payload.descriptor.format.channelCount =
        role == PlaneRole::Color ? 4 : 1;
    payload.descriptor.format.bitDepth = 8;
    payload.descriptor.format.colorSpace = ColorSpace::sRGB;
    payload.descriptor.format.origin = TextureOrigin::TopLeft;
    payload.descriptor.dimensions = GfVec2i(4, 4);

    static const uint8_t pixels[4 * 4 * 4] = {};
    CpuTexturePayload cpu;
    cpu.owner = anchor;
    cpu.data = pixels;
    cpu.byteSize = role == PlaneRole::Color ? sizeof(pixels) : 16u;
    cpu.rowStrideBytes = role == PlaneRole::Color ? 16u : 4u;
    payload.data = std::move(cpu);
    payload.completion.kind = CompletionKind::Immediate;
    return payload;
}

/// Minimal controllable source producing one CPU plane of a fixed role.
class SimpleSource final : public DynamicTextureSource
{
public:
    explicit SimpleSource(
        SourceKey key,
        PlaneRole role,
        std::shared_ptr<int> releaseCounter = nullptr)
        : _key(std::move(key))
        , _role(role)
        , _anchor(std::make_shared<int>(1))
        , _releases(releaseCounter ? std::move(releaseCounter)
                                   : std::make_shared<int>(0))
    {
        capabilities.kind = SourceKind::Procedural;
        capabilities.seekable = true;
        capabilities.deterministic = true;
        capabilities.timeBase = TimeBase{ 1.0, "seconds" };
        capabilities.nominalFrameRate = 24.0;
        capabilities.planes = PlaneMaskFromRole(role);
        PlaneDescriptor desc;
        desc.role = role;
        desc.format.layout = role == PlaneRole::Color
            ? PlaneLayout::FourChannel : PlaneLayout::SingleChannel;
        desc.format.dataType = PlaneDataType::UNorm8;
        desc.format.channelCount = role == PlaneRole::Color ? 4 : 1;
        desc.format.bitDepth = 8;
        desc.format.colorSpace = ColorSpace::sRGB;
        desc.dimensions = GfVec2i(4, 4);
        capabilities.planeDescriptors.push_back(desc);
        hints.preferredLookaheadSeconds = 0.05;
        SetPending();
    }

    void SetReady(double frameTime, uint64_t generation)
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _readiness = Readiness();
        _readiness.state = ReadinessState::Ready;
        _readiness.frameTime = frameTime;
        MediaRange range;
        range.start = frameTime - 0.5;
        range.end = frameTime + 0.5;
        _readiness.validRange = range;
        _readiness.generation = generation;
    }
    void SetPending()
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _readiness = Readiness();
        _readiness.state = ReadinessState::Pending;
    }
    void SetFailed(const std::string &reason)
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _readiness = Readiness();
        _readiness.state = ReadinessState::Failed;
        _readiness.reason = reason;
    }

    int ReleaseCount() const { return *_releases; }

    SourceKey GetKey() const override { return _key; }
    SourceCapabilities GetCapabilities() const override { return capabilities; }
    TimingHints GetTimingHints() const override { return hints; }

    Readiness GetReadiness(double, const MediaRange &) const override
    {
        std::lock_guard<std::mutex> lock(_mutex);
        return _readiness;
    }

    void Prefetch(const AcquireRequest &) override {}

    Readiness TryAcquire(
        const AcquireRequest &request,
        FrameLease *outLease) override
    {
        std::lock_guard<std::mutex> lock(_mutex);
        Readiness r = _readiness;
        if (r.state != ReadinessState::Ready &&
            r.state != ReadinessState::Stale) {
            return r;
        }
        if (!r.frameTime || !r.validRange) {
            return r;
        }
        if (outLease) {
            FrameLease lease;
            lease.sourceKey = _key;
            lease.frameTime = *r.frameTime;
            lease.validRange = *r.validRange;
            lease.generation = r.generation > 0 ? r.generation : 1;
            lease.planes.push_back(MakePlane(_role, _anchor));
            lease.releaseToken = std::make_shared<CountingToken>(_releases);
            *outLease = std::move(lease);
        }
        (void)request;
        return r;
    }

    SubscriptionId Subscribe(ReadinessCallback) override { return 1; }
    void Unsubscribe(SubscriptionId) override {}
    void Flush(double) override {}

    SourceKey _key;
    PlaneRole _role;
    SourceCapabilities capabilities;
    TimingHints hints;
    std::shared_ptr<int> _anchor;
    std::shared_ptr<int> _releases;
    mutable std::mutex _mutex;
    Readiness _readiness;
};

void TestCompositeRequiredOptionalAndRelease()
{
    auto colorReleases = std::make_shared<int>(0);
    auto depthReleases = std::make_shared<int>(0);
    auto color = std::make_shared<SimpleSource>(
        SourceKey{ "test", "color", "c" }, PlaneRole::Color, colorReleases);
    auto depth = std::make_shared<SimpleSource>(
        SourceKey{ "test", "depth", "d" }, PlaneRole::Depth, depthReleases);
    color->SetReady(0.0, 1);
    depth->SetPending();

    CompositeChild colorChild;
    colorChild.role = PlaneRole::Color;
    colorChild.required = true;
    colorChild.source = color;
    CompositeChild depthChild;
    depthChild.role = PlaneRole::Depth;
    depthChild.required = false;
    depthChild.source = depth;

    SourceKey compositeKey{ "composite", "cd", "main" };
    auto composite = std::make_shared<CompositeDynamicTextureSource>(
        compositeKey, std::vector<CompositeChild>{ colorChild, depthChild });

    auto caps = composite->GetCapabilities();
    Expect(caps.kind == SourceKind::Composite, "composite kind");
    Expect(caps.HasPlane(PlaneRole::Color) && caps.HasPlane(PlaneRole::Depth),
           "composite planes union");
    Expect(caps.deterministic && !caps.realtime, "composite caps flags");
    auto hints = composite->GetTimingHints();
    Expect(hints.preferredLookaheadSeconds >= 0.05,
           "composite hints aggregation");

    auto sched = CreateDynamicTextureScheduler();
    ConsumerHandleId h = sched->RegisterConsumer(
        compositeKey, composite, PlaneMaskFromRole(PlaneRole::Color),
        PlaneMaskFromRole(PlaneRole::Depth));
    FrameContext ctx;
    ctx.defaultTargetTime = 0.0;
    sched->PrepareFrame(ctx);
    CommitDecision d1 = sched->TryCommit(h);
    Expect(d1.action == CommitAction::BindNewLease && d1.HasLease(),
           "composite color-only bind");
    Expect(d1.HasLease() && d1.lease->HasPlane(PlaneRole::Color) &&
           !d1.lease->HasPlane(PlaneRole::Depth),
           "composite optional depth absent initially");
    Expect(color->ReleaseCount() == 0 && depth->ReleaseCount() == 0,
           "no child leases released while current");

    // Depth becomes ready; composite coherent lease gains depth plane.
    depth->SetReady(0.0, 2);
    sched->PrepareFrame(ctx);
    CommitDecision d2 = sched->TryCommit(h);
    Expect(d2.action == CommitAction::BindNewLease && d2.HasLease(),
           "composite depth-ready rebind");
    Expect(d2.HasLease() && d2.lease->HasPlane(PlaneRole::Color) &&
           d2.lease->HasPlane(PlaneRole::Depth),
           "composite coherent color+depth lease");
    Expect(color->ReleaseCount() == 0,
           "old child color lease retained until NotifyLeaseComplete");
    sched->NotifyLeaseComplete(h);
    Expect(color->ReleaseCount() == 1,
           "old composite child lease released on completion");
    sched->UnregisterConsumer(h);
    Expect(color->ReleaseCount() == 2 && depth->ReleaseCount() == 1,
           "composite releases all child leases exactly once");
    Expect(sched->GetStats().leasesOutstanding == 0,
           "composite scheduler outstanding zero");

    // Required depth failed -> composite failed/fallback; optional depth
    // failed does not block color.
    auto color2 = std::make_shared<SimpleSource>(
        SourceKey{ "test", "color2", "c" }, PlaneRole::Color);
    auto depth2 = std::make_shared<SimpleSource>(
        SourceKey{ "test", "depth2", "d" }, PlaneRole::Depth);
    color2->SetReady(0.0, 1);
    depth2->SetFailed("depth matte missing");
    CompositeChild reqColor;
    reqColor.role = PlaneRole::Color;
    reqColor.required = true;
    reqColor.source = color2;
    CompositeChild reqDepth;
    reqDepth.role = PlaneRole::Depth;
    reqDepth.required = true;
    reqDepth.source = depth2;
    auto compositeReq = std::make_shared<CompositeDynamicTextureSource>(
        SourceKey{ "composite", "req", "main" },
        std::vector<CompositeChild>{ reqColor, reqDepth });
    auto schedReq = CreateDynamicTextureScheduler();
    ConsumerHandleId hr = schedReq->RegisterConsumer(
        compositeReq->GetKey(), compositeReq,
        PlaneMaskFromRole(PlaneRole::Color) |
            PlaneMaskFromRole(PlaneRole::Depth), 0);
    FrameContext ctxReq;
    ctxReq.defaultTargetTime = 0.0;
    schedReq->PrepareFrame(ctxReq);
    CommitDecision failed = schedReq->TryCommit(hr);
    Expect(failed.action == CommitAction::ShowFallback ||
           failed.action == CommitAction::Failed,
           "composite required child failure blocks bind");
    schedReq->UnregisterConsumer(hr);

    // Optional child failure ignored, color still binds.
    depth2->SetFailed("optional failure");
    CompositeChild optDepth = reqDepth;
    optDepth.required = false;
    auto compositeOpt = std::make_shared<CompositeDynamicTextureSource>(
        SourceKey{ "composite", "opt", "main" },
        std::vector<CompositeChild>{ reqColor, optDepth });
    auto schedOpt = CreateDynamicTextureScheduler();
    ConsumerHandleId ho = schedOpt->RegisterConsumer(
        compositeOpt->GetKey(), compositeOpt,
        PlaneMaskFromRole(PlaneRole::Color), PlaneMaskFromRole(PlaneRole::Depth));
    schedOpt->PrepareFrame(ctxReq);
    CommitDecision opt = schedOpt->TryCommit(ho);
    Expect(opt.action == CommitAction::BindNewLease && opt.HasLease() &&
           opt.lease->HasPlane(PlaneRole::Color) &&
           !opt.lease->HasPlane(PlaneRole::Depth),
           "composite optional child failure does not block color");
    schedOpt->UnregisterConsumer(ho);
}

void TestRapidScrubAndLeaseAccounting()
{
    auto releases = std::make_shared<int>(0);
    auto source = std::make_shared<SimpleSource>(
        SourceKey{ "stress", "scrub", "s" }, PlaneRole::Color, releases);
    SchedulerConfig cfg;
    cfg.maxInFlightRequests = 2;
    auto sched = CreateDynamicTextureScheduler(cfg);
    ConsumerHandleId h = sched->RegisterConsumer(
        source->GetKey(), source, PlaneMaskFromRole(PlaneRole::Color), 0);

    uint64_t generation = 0;
    for (int i = 0; i < 1000; ++i) {
        // Non-monotonic rapid scrub targets and periodic readiness states.
        const double target = ((i * 37) % 97) * (1.0 / 24.0);
        if (i % 11 == 0) {
            source->SetPending();
        } else if (i % 37 == 0) {
            source->SetFailed("transient");
        } else {
            ++generation;
            source->SetReady(target, generation);
        }
        FrameContext ctx;
        ctx.nowSeconds = double(i) * (1.0 / 24.0);
        ctx.defaultTargetTime = target;
        ctx.playing = (i % 3) == 0;
        ctx.playbackRate = 1.0;
        ctx.defaultTolerance = 0.0;
        sched->PrepareFrame(ctx);
        CommitDecision d = sched->TryCommit(h);
        if (d.action == CommitAction::BindNewLease && d.HasLease()) {
            Expect(d.lease->generation >= 1, "stress bound generation");
        }
        if (i % 5 == 0) {
            sched->NotifyLeaseComplete(h);
        }
    }
    const SchedulerStats before = sched->GetStats();
    Expect(before.leasesAcquired >= before.leasesReleased,
           "stress acquired >= released");
    Expect(before.leasesOutstanding ==
               before.leasesAcquired - before.leasesReleased,
           "stress outstanding accounting");
    sched->UnregisterConsumer(h);
    const SchedulerStats after = sched->GetStats();
    Expect(after.leasesOutstanding == 0,
           "stress outstanding zero after unregister");
    Expect(after.leasesReleased == after.leasesAcquired,
           "stress all acquired leases released");
    Expect(*releases == after.leasesAcquired - after.leasesOutstanding,
           "provider release token count matches scheduler leases");
    Expect(after.leasesAcquired == after.bindNewLeaseCount + 0 ||
           after.leasesAcquired >= after.bindNewLeaseCount,
           "stress acquired >= binds");
}

void TestExplicitFlushAndBudgetLoop()
{
    auto releases = std::make_shared<int>(0);
    auto source = std::make_shared<SimpleSource>(
        SourceKey{ "stress", "budget", "b" }, PlaneRole::Color, releases);
    SchedulerConfig cfg;
    cfg.maxInFlightRequests = 1;
    auto sched = CreateDynamicTextureScheduler(cfg);
    ConsumerHandleId h = sched->RegisterConsumer(
        source->GetKey(), source, PlaneMaskFromRole(PlaneRole::Color), 0);
    source->SetPending();
    for (int i = 0; i < 200; ++i) {
        FrameContext ctx;
        ctx.nowSeconds = i * 0.1;
        ctx.defaultTargetTime = i * 0.25;
        ctx.playing = true;
        sched->PrepareFrame(ctx);
        if (i % 17 == 0) {
            sched->Flush(h);
        }
        if (i % 23 == 0) {
            source->SetReady(ctx.defaultTargetTime, uint64_t(i + 1));
            CommitDecision d = sched->TryCommit(h);
            if (d.action == CommitAction::BindNewLease) {
                sched->NotifyLeaseComplete(h);
            }
        }
    }
    sched->UnregisterConsumer(h);
    SchedulerStats stats = sched->GetStats();
    Expect(stats.leasesOutstanding == 0, "budget stress no outstanding lease");
    Expect(stats.leasesReleased == stats.leasesAcquired,
           "budget stress all leases released");
    Expect(*releases == stats.leasesAcquired,
           "budget stress provider token releases match");
    Expect(stats.requestsDropped >= 0 && stats.requestsCoalesced >= 0,
           "budget counters accessible");
}

void TestThreadedLiveCallbacksStress()
{
    auto registry = CreateDynamicTextureRegistry();
    RegisterSyntheticProviders(*registry);
    SourceOpenRequest req;
    req.key = SourceKey{ SyntheticProviderNames::LiveCamera, "threadcam", "t" };
    Diagnostic diag;
    auto base = registry->ResolveSource(req, &diag);
    auto live = std::dynamic_pointer_cast<LiveCameraSource>(base);
    Expect(bool(live), "thread stress live camera resolve");
    if (!live) {
        return;
    }
    auto sched = CreateDynamicTextureScheduler();
    ConsumerHandleId h = sched->RegisterConsumer(
        req.key, live, PlaneMaskFromRole(PlaneRole::Color), 0);
    std::atomic<bool> done{ false };
    std::thread producer([&live, &done]() {
        for (int i = 1; i <= 1000; ++i) {
            live->PushFrame(0.001 * i, uint32_t(i));
        }
        done.store(true);
    });
    int loops = 0;
    while (!done.load() || loops < 50) {
        FrameContext ctx;
        ctx.nowSeconds = 0.001 * loops;
        ctx.defaultTargetTime = 0.001 * loops;
        const uint64_t gen = live->GetFrameGeneration();
        (void)gen;
        // Use capture time as target to exercise Ready path when available.
        ctx.defaultTargetTime = 0.001 * loops;
        sched->PrepareFrame(ctx);
        CommitDecision d = sched->TryCommit(h);
        if (d.action == CommitAction::BindNewLease) {
            sched->NotifyLeaseComplete(h);
        }
        ++loops;
        if (loops > 5000) {
            break;
        }
    }
    producer.join();
    sched->UnregisterConsumer(h);
    SchedulerStats stats = sched->GetStats();
    Expect(stats.leasesOutstanding == 0,
           "threaded callback stress no outstanding lease");
    Expect(live->GetFrameGeneration() == 1000,
           "threaded live camera all frames pushed");
}

// ---------------------------------------------------------------------------
// Stock hdSt regression checks
// ---------------------------------------------------------------------------

std::vector<HdStMaterialNetwork::TextureDescriptor> ProcessTestMaterial(
    HdStResourceRegistry *registry,
    const std::string &fileValue,
    bool explicitIdentifier = false,
    HdStTextureIdentifier explicitId = HdStTextureIdentifier())
{
    HdMaterialNetworkMap map;
    HdMaterialNetwork &network = map.map[HdMaterialTerminalTokens->surface];
    HdMaterialNode texNode;
    texNode.path = SdfPath("/RegMat/Tex");
    texNode.identifier = TfToken("UsdUVTexture");
    texNode.parameters[TfToken("file")] = explicitIdentifier
        ? VtValue(explicitId) : VtValue(fileValue);
    HdMaterialNode surfNode;
    surfNode.path = SdfPath("/RegMat/Surface");
    surfNode.identifier = TfToken("UsdPreviewSurface");
    HdMaterialRelationship rel;
    rel.inputId = texNode.path;
    rel.inputName = TfToken("rgb");
    rel.outputId = surfNode.path;
    rel.outputName = TfToken("diffuseColor");
    network.relationships.push_back(rel);
    network.nodes.push_back(texNode);
    network.nodes.push_back(surfNode);
    map.terminals.push_back(surfNode.path);
    HdStMaterialNetwork processor;
    processor.ProcessMaterialNetwork(SdfPath("/RegMat"), map, registry);
    return processor.GetTextureDescriptors();
}

class LegacyDynamicSubId final : public HdStDynamicUvSubtextureIdentifier
{
public:
    std::unique_ptr<HdStSubtextureIdentifier> Clone() const override
    {
        return std::make_unique<LegacyDynamicSubId>();
    }
    HdStDynamicUvTextureImplementation *GetTextureImplementation() const override;
protected:
    ID _Hash() const override { return 0x1234567; }
};

class LegacyDynamicImpl final : public HdStDynamicUvTextureImplementation
{
public:
    void Load(HdStDynamicUvTextureObject *texture) override
    {
        _pixels = { 255, 0, 0, 255, 0, 255, 0, 255,
                    0, 0, 255, 255, 255, 255, 0, 255 };
        class CpuData final : public HdStTextureCpuData
        {
        public:
            CpuData(std::shared_ptr<std::vector<uint8_t>> px)
                : _px(std::move(px))
            {
                _desc.usage = HgiTextureUsageBitsShaderRead;
                _desc.format = HgiFormatUNorm8Vec4;
                _desc.type = HgiTextureType2D;
                _desc.dimensions = GfVec3i(2, 2, 1);
                _desc.pixelsByteSize = _px->size();
                _desc.initialData = _px->data();
            }
            const HgiTextureDesc &GetTextureDesc() const override { return _desc; }
            bool GetGenerateMipmaps() const override { return false; }
            bool IsValid() const override { return true; }
        private:
            std::shared_ptr<std::vector<uint8_t>> _px;
            HgiTextureDesc _desc;
        };
        auto px = std::make_shared<std::vector<uint8_t>>(_pixels);
        texture->SetCpuData(std::make_unique<CpuData>(std::move(px)));
    }
    void Commit(HdStDynamicUvTextureObject *texture) override
    {
        texture->DestroyTexture();
        if (HdStTextureCpuData *cpu = texture->GetCpuData()) {
            if (cpu->IsValid()) {
                texture->CreateTexture(cpu->GetTextureDesc());
            }
        }
        texture->SetCpuData(nullptr);
    }
    bool IsValid(const HdStDynamicUvTextureObject *texture) override
    {
        return static_cast<bool>(texture->GetTexture());
    }
private:
    std::vector<uint8_t> _pixels;
};

HdStDynamicUvTextureImplementation *LegacyDynamicSubId::GetTextureImplementation() const
{
    static LegacyDynamicImpl impl;
    return &impl;
}

void TestStockHdStRegressions()
{
    TfErrorMark errorMark;
    std::unique_ptr<Hgi> hgi = Hgi::CreatePlatformDefaultHgi();
    Expect(bool(hgi), "stock regression Hgi backend");
    if (!hgi) {
        return;
    }
    auto session = CreateHdDynamicTextureSession();
    RegisterSyntheticProviders(session->GetRegistry());
    {
        HdStResourceRegistry registry(hgi.get());
        registry.SetDynamicTextureResolver(session->GetResolver());

        // Resolver declines static paths -> stock asset UV identifier.
        auto staticDescs = ProcessTestMaterial(
            &registry, "textures/static_albedo.png");
        Expect(staticDescs.size() == 1, "static UV descriptor count");
        if (!staticDescs.empty()) {
            Expect(staticDescs[0].type == HdStTextureType::Uv,
                   "static UV descriptor type");
            Expect(dynamic_cast<const HdStAssetUvSubtextureIdentifier *>(
                       staticDescs[0].textureId.GetSubtextureIdentifier()) != nullptr,
                   "static UV uses asset subtexture identifier");
            Expect(dynamic_cast<const HdStDynamicUvSubtextureIdentifier *>(
                       staticDescs[0].textureId.GetSubtextureIdentifier()) == nullptr,
                   "static UV not hijacked by dynamic resolver");
        }

        // UDIM path remains stock UDIM dispatch.
        auto udimDescs = ProcessTestMaterial(
            &registry, "textures/plate.<UDIM>.png");
        Expect(udimDescs.size() == 1, "UDIM descriptor count");
        if (!udimDescs.empty()) {
            Expect(udimDescs[0].type == HdStTextureType::Udim,
                   "UDIM descriptor type");
            Expect(dynamic_cast<const HdStUdimSubtextureIdentifier *>(
                       udimDescs[0].textureId.GetSubtextureIdentifier()) != nullptr,
                   "UDIM subtexture identifier preserved");
        }

        // Explicit HdStTextureIdentifier parameter still accepted.
        HdStTextureIdentifier explicitId(
            TfToken("explicit-static.png"),
            std::make_unique<HdStAssetUvSubtextureIdentifier>(
                false, false, TfToken("auto")));
        auto explicitDescs = ProcessTestMaterial(
            &registry, std::string(), true, explicitId);
        Expect(explicitDescs.size() == 1 &&
               explicitDescs[0].type == HdStTextureType::Uv &&
               explicitDescs[0].textureId.GetFilePath() ==
                   TfToken("explicit-static.png"),
               "explicit HdStTextureIdentifier parameter accepted");

        // Ptex identifier public API/type/hash remains intact.
        HdStPtexSubtextureIdentifier ptexId(false);
        auto ptexClone = ptexId.Clone();
        Expect(ptexClone && hash_value(ptexId) == hash_value(*ptexClone),
               "Ptex subtexture identifier construction/clone/hash");

        // Legacy dynamic UV texture implementation still works through stock
        // texture handle commit path (no PollForUpdate override).
        {
            HdSt_TextureHandleRegistry handles(&registry);
            HdStTextureIdentifier legacyId(
                TfToken("legacy-dynamic-texture"),
                std::make_unique<LegacyDynamicSubId>());
            auto handle = handles.AllocateTextureHandle(
                legacyId,
                HdStTextureType::Uv,
                HdSamplerParameters(
                    HdWrapClamp, HdWrapClamp, HdWrapClamp,
                    HdMinFilterNearest, HdMagFilterNearest),
                0, HdStShaderCodePtr());
            Expect(bool(handle), "legacy dynamic UV handle allocate");
            handles.Commit();
            auto dynObj = handle
                ? std::dynamic_pointer_cast<HdStDynamicUvTextureObject>(
                      handle->GetTextureObject())
                : nullptr;
            Expect(bool(dynObj) && bool(dynObj->GetTexture()) &&
                   dynObj->IsValid(),
                   "legacy dynamic UV Load/Commit still succeeds");
            dynObj.reset();
            handle.reset();
        }
    }
    Expect(errorMark.IsClean(), "stock regression no Tf errors");
}

} // namespace

int main()
{
    TestCompositeRequiredOptionalAndRelease();
    TestRapidScrubAndLeaseAccounting();
    TestExplicitFlushAndBudgetLoop();
    TestThreadedLiveCallbacksStress();
    TestStockHdStRegressions();

    if (g_failures != 0) {
        std::fprintf(stderr, "prototype stress/regression: %d/%d checks FAILED\n",
                     g_failures, g_checks);
        return 1;
    }
    std::printf("prototype stress/regression: OK (%d checks)\n", g_checks);
    return 0;
}
