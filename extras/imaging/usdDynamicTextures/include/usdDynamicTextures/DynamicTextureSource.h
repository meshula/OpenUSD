//
// Copyright 2026
//
// Source/provider/registry interfaces for the dynamic texture contract.
// Implementations are provided by plugins/prototypes; this header defines the
// arms-length contract boundary.
#ifndef USD_DYNAMIC_TEXTURES_DYNAMIC_TEXTURE_SOURCE_H
#define USD_DYNAMIC_TEXTURES_DYNAMIC_TEXTURE_SOURCE_H

#include "pxr/pxr.h"
#include "usdDynamicTextures/Api.h"
#include "usdDynamicTextures/DynamicTextureTypes.h"

#include <memory>

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

/// A dynamic/streaming texture source. All methods must be safe to call from
/// the render/scheduler thread except where noted; Prefetch and TryAcquire
/// must never block on I/O, decode, or GPU waits.
class DynamicTextureSource
{
public:
    virtual ~DynamicTextureSource() = default;

    virtual SourceKey GetKey() const = 0;
    virtual SourceCapabilities GetCapabilities() const = 0;
    virtual TimingHints GetTimingHints() const = 0;

    /// Non-blocking readiness query for target/acceptable range. Includes
    /// pending/preroll/ready/stale/failed state and current generation.
    virtual Readiness GetReadiness(
        double targetTime,
        const MediaRange &acceptableRange) const = 0;

    /// Queue/prefetch work ahead of a render target. Must return immediately;
    /// implementations may coalesce/drop work per source policy.
    virtual void Prefetch(const AcquireRequest &request) = 0;

    /// Attempt to acquire a ready frame lease for request. Never blocks on
    /// I/O/decode/GPU wait. If a usable lease is produced, outLease is filled
    /// and the returned readiness reflects the acquired frame (Ready; Stale
    /// only for Latest policy if allowed). Otherwise returns pending/stale/
    /// failed/... and leaves outLease empty.
    virtual Readiness TryAcquire(
        const AcquireRequest &request,
        FrameLease *outLease) = 0;

    /// Subscribe/unsubscribe to readiness/generation transition callbacks.
    /// Callbacks must not be invoked synchronously from Subscribe/Unsubscribe.
    virtual SubscriptionId Subscribe(ReadinessCallback callback) = 0;
    virtual void Unsubscribe(SubscriptionId subscriptionId) = 0;

    /// Drop/coalesce work for target jumps (scrub/loop/restart/live drop).
    virtual void Flush(double newestTargetHint) = 0;
};

/// Provider/factory for one or more source schemes/types. Session-scoped
/// instances live behind a DynamicTextureRegistry, not process-global state.
class SourceProvider
{
public:
    virtual ~SourceProvider() = default;

    virtual std::string GetProviderName() const = 0;
    virtual bool CanResolve(const SourceOpenRequest &request) const = 0;

    /// Open/resolve a source. Returns nullptr and fills diagnostic on failure
    /// (diagnostic may be null if caller does not care).
    virtual std::shared_ptr<DynamicTextureSource> OpenSource(
        const SourceOpenRequest &request,
        Diagnostic *diagnostic) = 0;
};

/// Session-scoped provider registry. Resolves source keys/locations to source
/// instances and owns provider registration.
class DynamicTextureRegistry
{
public:
    virtual ~DynamicTextureRegistry() = default;

    virtual void RegisterProvider(std::shared_ptr<SourceProvider> provider) = 0;
    virtual void UnregisterProvider(const std::string &providerName) = 0;
    virtual void Clear() = 0;

    virtual std::shared_ptr<DynamicTextureSource> ResolveSource(
        const SourceOpenRequest &request,
        Diagnostic *diagnostic) = 0;
};

/// Factory implemented by the plugin/prototype library.
USD_DYNAMIC_TEXTURES_EXPORT
std::unique_ptr<DynamicTextureRegistry> CreateDynamicTextureRegistry();

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE

#endif
