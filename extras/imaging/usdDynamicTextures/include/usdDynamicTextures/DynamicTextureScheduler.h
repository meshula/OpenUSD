//
// Copyright 2026
//
// Scheduler-side contract interfaces for readiness/generation-driven dynamic
// textures. See docs/scheduler-spec.md. Concrete scheduler implementation is
// provided by the prototype scheduler source; this header keeps the public
// contract boundary stable.
#ifndef USD_DYNAMIC_TEXTURES_DYNAMIC_TEXTURE_SCHEDULER_H
#define USD_DYNAMIC_TEXTURES_DYNAMIC_TEXTURE_SCHEDULER_H

#include "pxr/pxr.h"
#include "usdDynamicTextures/Api.h"
#include "usdDynamicTextures/DynamicTextureSource.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

using ConsumerHandleId = uint64_t;

enum class FallbackPolicy
{
    HoldLastReady = 0,    // keep last committed lease; if none use fallback
    FallbackImmediately,  // show fallback whenever not ready
    HoldThenFallback,     // hold previous up to fallbackAfterSeconds
    Fail                  // no fallback texture; mark failed
};

struct FallbackConfig
{
    FallbackPolicy policy = FallbackPolicy::HoldLastReady;
    double fallbackAfterSeconds = 0.0;
    bool allowStale = true;
    double maxStaleSeconds = 0.0;  // <= source stale tolerance when > 0
    bool fallbackDiagnosticOnUse = true;
};

struct SchedulerConfig
{
    double maxLookaheadSeconds = 0.0;
    std::optional<size_t> maxBytesInFlight;
    std::optional<uint32_t> maxInFlightRequests;
    bool allowStaleByDefault = true;
};

struct FrameContext
{
    /// Host/scheduler clock for diagnostics/deadline calculations (seconds).
    double nowSeconds = 0.0;
    /// Default target media time for sources not explicitly listed.
    double defaultTargetTime = 0.0;
    /// Playback rate in source time units per second (e.g. 1.0 = real time).
    double playbackRate = 1.0;
    bool playing = false;
    /// Default acceptable half-width/tolerance around target (source timebase).
    double defaultTolerance = 0.0;
    double defaultStaleToleranceSeconds = 0.0;
    std::optional<double> frameDeadlineSecondsFromNow;
    std::optional<uint32_t> preferredProxyLevel;
    /// Per-source target overrides (project runtime/MediaAPI/Clock mapped time).
    std::vector<std::pair<SourceKey, double>> sourceTargetTimes;

    bool FindTargetForSource(const SourceKey &key, double *outTarget) const
    {
        for (const auto &entry : sourceTargetTimes) {
            if (entry.first == key) {
                if (outTarget) {
                    *outTarget = entry.second;
                }
                return true;
            }
        }
        return false;
    }
};

enum class CommitAction
{
    NoChange = 0,  // no visible change; no Storm dirty/commit needed
    BindNewLease,  // new FrameLease generation is ready for commit
    HoldPrevious,  // not ready; keep previous committed frame (no dirty)
    ShowFallback,  // not ready; switch to/show fallback texture once
    Failed
};

struct CommitDecision
{
    CommitAction action = CommitAction::NoChange;
    Readiness readiness;
    uint64_t generation = 0;
    /// Shared lease for BindNewLease. Scheduler and adapter/consumer keep
    /// shared ownership until NotifyLeaseComplete/destruction retires it.
    std::shared_ptr<FrameLease> lease;
    Diagnostic diagnostic;

    CommitDecision() = default;
    CommitDecision(const CommitDecision &) = delete;
    CommitDecision &operator=(const CommitDecision &) = delete;
    CommitDecision(CommitDecision &&) noexcept = default;
    CommitDecision &operator=(CommitDecision &&) noexcept = default;

    bool HasLease() const { return lease && lease->IsValid(); }
};

struct SchedulerStats
{
    uint64_t framesPrepared = 0;
    uint64_t prefetchIssued = 0;
    uint64_t requestsCoalesced = 0;
    uint64_t requestsDropped = 0;
    uint64_t leasesAcquired = 0;
    uint64_t leasesReleased = 0;
    uint64_t leasesOutstanding = 0;
    uint64_t bindNewLeaseCount = 0;
    uint64_t holdPreviousCount = 0;
    uint64_t fallbackUsedCount = 0;
    uint64_t staleFrameUsedCount = 0;
    uint64_t prerollMissCount = 0;
    uint64_t lateFrameCount = 0;
    uint64_t leaseStarvationCount = 0;
    uint64_t sourceFailedCount = 0;
};

/// Per-render-session / per-view scheduler interface (docs/scheduler-spec.md).
class DynamicTextureScheduler
{
public:
    virtual ~DynamicTextureScheduler() = default;

    /// Register a consumer handle for a source (may reuse same source for
    /// multiple handles). Returns 0 on invalid registration.
    virtual ConsumerHandleId RegisterConsumer(
        const SourceKey &sourceKey,
        std::shared_ptr<DynamicTextureSource> source,
        PlaneMask requiredPlanes,
        PlaneMask optionalPlanes,
        const FallbackConfig &fallback = FallbackConfig()) = 0;

    virtual void UnregisterConsumer(ConsumerHandleId handleId) = 0;

    /// Update frame time/targets and run prefetch/preroll planning/polling.
    virtual void PrepareFrame(const FrameContext &context) = 0;

    /// Attempt a non-blocking commit decision for one consumer handle using
    /// the latest FrameContext. BindNewLease populates decision.lease.
    virtual CommitDecision TryCommit(ConsumerHandleId handleId) = 0;

    /// Signal that GPU work using a previously adopted lease has completed so
    /// retired/previous leases can be released promptly.
    virtual void NotifyLeaseComplete(ConsumerHandleId handleId) = 0;

    /// Explicitly drop/coalesce in-flight work for a handle/source (seek/scrub
    /// or host-driven flush).
    virtual void Flush(ConsumerHandleId handleId) = 0;

    virtual SchedulerStats GetStats() const = 0;
};

USD_DYNAMIC_TEXTURES_EXPORT
std::unique_ptr<DynamicTextureScheduler> CreateDynamicTextureScheduler(
    const SchedulerConfig &config = SchedulerConfig());

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE

#endif
