//
// Copyright 2026
//
// Scaffold smoke test: includes all public contract headers, exercises the
// session registry factory/provider resolution, and verifies scheduler header
// interface types compile without a concrete scheduler implementation yet.
#include "usdDynamicTextures/DynamicTextureContract.h"
#include "usdDynamicTextures/DynamicTextureScheduler.h"

#include <cstdio>
#include <memory>
#include <string>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace UsdDynamicTextures;

namespace {

class StubSource final : public DynamicTextureSource
{
public:
    explicit StubSource(SourceKey key) : _key(std::move(key)) {}

    SourceKey GetKey() const override { return _key; }
    SourceCapabilities GetCapabilities() const override
    {
        SourceCapabilities caps;
        caps.kind = SourceKind::Procedural;
        caps.deterministic = true;
        caps.planes = PlaneMaskFromRole(PlaneRole::Color);
        return caps;
    }
    TimingHints GetTimingHints() const override { return TimingHints(); }
    Readiness GetReadiness(double, const MediaRange &) const override
    {
        Readiness r;
        r.state = ReadinessState::Idle;
        return r;
    }
    void Prefetch(const AcquireRequest &) override {}
    Readiness TryAcquire(const AcquireRequest &, FrameLease *) override
    {
        return GetReadiness(0.0, MediaRange());
    }
    SubscriptionId Subscribe(ReadinessCallback) override { return 0; }
    void Unsubscribe(SubscriptionId) override {}
    void Flush(double) override {}

private:
    SourceKey _key;
};

class StubProvider final : public SourceProvider
{
public:
    StubProvider(std::string name, std::string claimProvider, bool fail)
        : _name(std::move(name))
        , _claimProvider(std::move(claimProvider))
        , _fail(fail)
    {
    }

    std::string GetProviderName() const override { return _name; }
    bool CanResolve(const SourceOpenRequest &request) const override
    {
        return request.key.provider == _claimProvider;
    }
    std::shared_ptr<DynamicTextureSource> OpenSource(
        const SourceOpenRequest &request,
        Diagnostic *diagnostic) override
    {
        if (_fail) {
            if (diagnostic) {
                diagnostic->code = DiagnosticCodes::SourceOpenFailed;
                diagnostic->message = "stub provider failure";
            }
            return nullptr;
        }
        return std::make_shared<StubSource>(request.key);
    }

private:
    std::string _name;
    std::string _claimProvider;
    bool _fail = false;
};

int Fail(const char *msg)
{
    std::fprintf(stderr, "contract scaffold smoke: %s\n", msg);
    return 1;
}

} // namespace

int main()
{
    // Public contract/scaffold headers compile and link.
    std::unique_ptr<DynamicTextureRegistry> registry = CreateDynamicTextureRegistry();
    if (!registry) {
        return Fail("CreateDynamicTextureRegistry returned null");
    }

    Diagnostic diagnostic;
    SourceOpenRequest missing;
    missing.key = SourceKey{ "proc", "demo", "use1" };
    if (registry->ResolveSource(missing, &diagnostic) != nullptr ||
        diagnostic.code != DiagnosticCodes::SourceMissing) {
        return Fail("unclaimed source must report SourceMissing");
    }

    auto provider = std::make_shared<StubProvider>("procProvider", "proc", false);
    registry->RegisterProvider(provider);
    SourceOpenRequest ok;
    ok.key = SourceKey{ "proc", "demo", "use1" };
    std::shared_ptr<DynamicTextureSource> source =
        registry->ResolveSource(ok, &diagnostic);
    if (!source || source->GetKey() != ok.key ||
        source->GetCapabilities().kind != SourceKind::Procedural) {
        return Fail("provider resolution");
    }

    // A claimed-but-failing provider reports its diagnostic and does not fall
    // through silently to another provider.
    auto failing = std::make_shared<StubProvider>("failing", "video", true);
    registry->RegisterProvider(failing);
    SourceOpenRequest bad;
    bad.key = SourceKey{ "video", "missing.mov", "" };
    diagnostic = Diagnostic();
    if (registry->ResolveSource(bad, &diagnostic) != nullptr ||
        diagnostic.code != DiagnosticCodes::SourceOpenFailed) {
        return Fail("provider open failure diagnostic");
    }

    // Replacement/unregistration semantics.
    registry->RegisterProvider(std::make_shared<StubProvider>("procProvider", "proc", true));
    diagnostic = Diagnostic();
    if (registry->ResolveSource(ok, &diagnostic) != nullptr ||
        diagnostic.code != DiagnosticCodes::SourceOpenFailed) {
        return Fail("provider replacement semantics");
    }
    registry->UnregisterProvider("procProvider");
    diagnostic = Diagnostic();
    if (registry->ResolveSource(ok, &diagnostic) != nullptr ||
        diagnostic.code != DiagnosticCodes::SourceMissing) {
        return Fail("unregister semantics");
    }
    registry->Clear();

    // Scheduler contract types compile / can be declared (implementation task
    // follows separately).
    SchedulerConfig config;
    config.maxLookaheadSeconds = 0.25;
    FallbackConfig fallback;
    fallback.policy = FallbackPolicy::HoldLastReady;
    FrameContext context;
    context.nowSeconds = 1.0;
    context.sourceTargetTimes.emplace_back(ok.key, 24.0);
    double target = 0.0;
    if (!context.FindTargetForSource(ok.key, &target) || target != 24.0) {
        return Fail("FrameContext target lookup");
    }
    CommitDecision decision;
    decision.action = CommitAction::NoChange;
    SchedulerStats stats;
    if (stats.leasesOutstanding != 0) {
        return Fail("SchedulerStats defaults");
    }

    std::printf("contract scaffold smoke: OK\n");
    return 0;
}
