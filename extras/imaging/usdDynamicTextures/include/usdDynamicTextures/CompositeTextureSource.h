//
// Copyright 2026
//
// Composite dynamic texture source: synchronizes separate child sources
// (e.g. color + alpha + depth) into coherent multi-plane leases with
// aggregate readiness/hints/generation and exactly-once child lease release.
#ifndef USD_DYNAMIC_TEXTURES_COMPOSITE_TEXTURE_SOURCE_H
#define USD_DYNAMIC_TEXTURES_COMPOSITE_TEXTURE_SOURCE_H

#include "pxr/pxr.h"
#include "usdDynamicTextures/DynamicTextureContract.h"

#include <memory>
#include <mutex>
#include <string>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

struct CompositeChild
{
    PlaneRole role = PlaneRole::Color;
    bool required = true;
    std::shared_ptr<DynamicTextureSource> source;
};

class CompositeDynamicTextureSource final : public DynamicTextureSource
{
public:
    CompositeDynamicTextureSource(
        SourceKey key,
        std::vector<CompositeChild> children);
    ~CompositeDynamicTextureSource() override;

    SourceKey GetKey() const override { return _key; }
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

    const std::vector<CompositeChild> &GetChildren() const { return _children; }

private:
    Readiness BuildReadiness(
        const AcquireRequest &request,
        const std::vector<Readiness> &childReadiness) const;
    uint64_t PredictGeneration(
        const std::vector<Readiness> &childReadiness) const;
    std::string MakeContentKey(
        const std::vector<Readiness> &childReadiness) const;
    Readiness AggregateState(
        const std::vector<Readiness> &childReadiness,
        double targetTime,
        const MediaRange &acceptableRange) const;

    SourceKey _key;
    std::vector<CompositeChild> _children;

    mutable std::mutex _mutex;
    mutable uint64_t _lastGeneration = 0;
    mutable std::string _lastContentKey;

    mutable std::mutex _callbackMutex;
    uint64_t _nextSubscription = 0;
    std::vector<std::pair<SubscriptionId, ReadinessCallback>> _callbacks;
    std::vector<std::pair<SubscriptionId, std::vector<SubscriptionId>>> _childSubscriptions;
};

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE

#endif
