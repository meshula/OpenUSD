//
// Copyright 2026
//
// Deterministic scheduler/readiness/generation implementation for the dynamic
// texture contract. See docs/scheduler-spec.md for the normative rules.
#include "usdDynamicTextures/DynamicTextureScheduler.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

namespace {

constexpr double kEps = 1e-9;

double NaN()
{
    return std::numeric_limits<double>::quiet_NaN();
}

bool IsLiveMode(const SourceCapabilities &caps)
{
    return caps.latestFrameOnly || (!caps.deterministic && caps.realtime);
}

bool HasAllPlanes(const FrameLease &lease, PlaneMask required)
{
    for (PlaneRole role : { PlaneRole::Color, PlaneRole::Alpha,
                            PlaneRole::Depth, PlaneRole::Other }) {
        if (HasPlane(required, role) && !lease.HasPlane(role)) {
            return false;
        }
    }
    return true;
}

class SessionDynamicTextureScheduler final : public DynamicTextureScheduler
{
public:
    explicit SessionDynamicTextureScheduler(const SchedulerConfig &config)
        : _config(config)
    {
    }

    ~SessionDynamicTextureScheduler() override
    {
        std::vector<ConsumerHandleId> ids;
        ids.reserve(_handles.size());
        for (const auto &entry : _handles) {
            ids.push_back(entry.first);
        }
        for (ConsumerHandleId id : ids) {
            UnregisterConsumer(id);
        }
        _handles.clear();
        _sources.clear();
    }

    ConsumerHandleId RegisterConsumer(
        const SourceKey &sourceKey,
        std::shared_ptr<DynamicTextureSource> source,
        PlaneMask requiredPlanes,
        PlaneMask optionalPlanes,
        const FallbackConfig &fallback) override
    {
        if (!source || requiredPlanes == 0 || sourceKey.IsEmpty()) {
            return 0;
        }

        std::shared_ptr<SourceUse> use = GetOrCreateSourceUse(sourceKey, source);
        if (!use) {
            return 0;
        }

        ConsumerHandleId id = _nextHandleId++;
        ConsumerState state;
        state.id = id;
        state.sourceKey = sourceKey;
        state.use = use;
        state.requiredPlanes = requiredPlanes;
        state.optionalPlanes = optionalPlanes & ~requiredPlanes;
        state.fallback = fallback;
        _handles.emplace(id, std::move(state));
        return id;
    }

    void UnregisterConsumer(ConsumerHandleId handleId) override
    {
        auto it = _handles.find(handleId);
        if (it == _handles.end()) {
            return;
        }
        ConsumerState &state = it->second;
        ReleaseAllLeases(state);
        std::shared_ptr<SourceUse> use = state.use;
        _handles.erase(it);

        if (use) {
            bool stillUsed = false;
            for (const auto &entry : _handles) {
                if (entry.second.use == use) {
                    stillUsed = true;
                    break;
                }
            }
            if (!stillUsed) {
                ReleasePendingRequests(use, /*countDropped=*/true);
                if (use->subscriptionId != 0 && use->source) {
                    use->source->Unsubscribe(use->subscriptionId);
                    use->subscriptionId = 0;
                }
                for (auto srcIt = _sources.begin(); srcIt != _sources.end(); ++srcIt) {
                    if (srcIt->second == use) {
                        _sources.erase(srcIt);
                        break;
                    }
                }
            }
        }
    }

    void PrepareFrame(const FrameContext &context) override
    {
        _context = context;
        _hasContext = true;
        ++_stats.framesPrepared;

        // Drain provider callback queues (thread-safe enqueue from callbacks).
        for (auto &entry : _sources) {
            DrainNotifications(entry.second);
        }

        for (auto &entry : _handles) {
            ConsumerState &state = entry.second;
            SourceUse &use = *state.use;

            if (!use.source) {
                continue;
            }

            const double target = TargetForHandle(state);
            const double tolerance = std::max(0.0, context.defaultTolerance);

            // Target jumps trigger flush/epoch reset and preroll tracking.
            bool targetChanged = false;
            if (state.hasLastTarget &&
                std::fabs(target - state.lastTarget) > std::max(tolerance, kEps)) {
                targetChanged = true;
                ++use.requestEpoch;
                ReleasePendingRequests(state.use, /*countDropped=*/true);
                use.lastPrefetchTarget = NaN();
                use.source->Flush(target);
                state.prerollTracking = true;
                state.prerollStartTime = context.nowSeconds;
                state.prerollMissReported = false;
                state.lateReported = false;
                state.hasNotReadySince = false;
            } else if (!state.hasLastTarget) {
                targetChanged = true;
                state.prerollTracking = true;
                state.prerollStartTime = context.nowSeconds;
                state.prerollMissReported = false;
                state.lateReported = false;
            }
            state.lastTarget = target;
            state.hasLastTarget = true;

            const bool capabilitiesOk =
                (use.capabilities.planes & state.requiredPlanes) ==
                state.requiredPlanes;
            if (!capabilitiesOk) {
                continue;
            }

            const double lead = LeadSeconds(use);
            double lookahead = std::max(
                use.hints.preferredLookaheadSeconds, lead);
            if (_config.maxLookaheadSeconds > 0.0) {
                lookahead = std::max(
                    lead, std::min(lookahead, _config.maxLookaheadSeconds));
            }

            // Request current target when no committed frame is held, the
            // target changed / is not covered by the committed lease, or the
            // handle is waiting in a not-ready phase (paused/scrub/first
            // frame/recovery).
            const bool committedCoversTarget =
                state.committedLease &&
                state.committedLease->validRange.Contains(target, tolerance);
            const bool needCurrent =
                !committedCoversTarget || targetChanged ||
                state.hasNotReadySince || state.fallbackVisible ||
                state.failedState;
            if (needCurrent) {
                AcquireRequest currentReq =
                    BuildRequest(state, use, context, target, tolerance);
                currentReq.urgency = RequestUrgency::RenderCritical;
                MaybeIssuePrefetch(state, use, currentReq, context.nowSeconds);
            }

            if (context.playing && context.playbackRate > 0.0 &&
                !use.capabilities.latestFrameOnly &&
                use.capabilities.seekable && lookahead > 0.0) {
                const double futureTarget =
                    target + context.playbackRate * lookahead;
                AcquireRequest futureReq =
                    BuildRequest(state, use, context, futureTarget, tolerance);
                futureReq.urgency = RequestUrgency::Preroll;
                MaybeIssuePrefetch(state, use, futureReq, context.nowSeconds);
            }
        }

        // Preroll misses: target stayed not-ready longer than reasonable
        // seek/latency+preroll expectation.
        for (auto &entry : _handles) {
            ConsumerState &state = entry.second;
            SourceUse &use = *state.use;
            if (!state.prerollTracking || state.prerollMissReported ||
                state.committedLease) {
                continue;
            }
            const double expected = use.hints.seekLatencySeconds +
                LeadSeconds(use);
            if (context.nowSeconds - state.prerollStartTime > expected + kEps) {
                ++_stats.prerollMissCount;
                state.prerollMissReported = true;
            }
        }
    }

    CommitDecision TryCommit(ConsumerHandleId handleId) override
    {
        CommitDecision decision;
        auto it = _handles.find(handleId);
        if (it == _handles.end()) {
            decision.action = CommitAction::Failed;
            decision.diagnostic.code = DiagnosticCodes::SourceMissing;
            decision.diagnostic.message =
                "Scheduler handle is not registered";
            return decision;
        }
        ConsumerState &state = it->second;
        SourceUse &use = *state.use;
        if (!use.source) {
            decision.action = CommitAction::Failed;
            decision.diagnostic.code = DiagnosticCodes::SourceMissing;
            return decision;
        }

        DrainNotifications(state.use);

        const double target = TargetForHandle(state);
        const double tolerance = std::max(0.0, _context.defaultTolerance);
        AcquireRequest request = BuildRequest(
            state, use, _context, target, tolerance);
        request.urgency = RequestUrgency::RenderCritical;

        // Required plane capability check.
        if ((use.capabilities.planes & state.requiredPlanes) !=
            state.requiredPlanes) {
            Readiness r;
            r.state = ReadinessState::Failed;
            r.reason = "source lacks required plane role(s)";
            state.lastReadiness = r;
            decision.diagnostic.code = DiagnosticCodes::UnsupportedPlane;
            decision.diagnostic.message = r.reason;
            ApplySourceFailureBookkeeping(state);
            ApplyNotReadyDecision(
                state, r, _context, /*forceFallbackDiagnostic=*/true,
                &decision);
            return decision;
        }

        Readiness r = use.source->GetReadiness(target, request.acceptableRange);
        state.lastReadiness = r;

        // A lease can only be usable if readiness/capability validation says
        // so. Stale is allowed only for live/latest requests with policy.
        const bool usable = IsReadinessUsable(
            r, request, state.fallback, use.capabilities, target, tolerance);

        if (usable) {
            const uint64_t readyGen = r.generation;
            if (state.committedLease &&
                state.committedGeneration == readyGen &&
                !state.fallbackVisible && !state.failedState) {
                decision.action = CommitAction::NoChange;
                decision.readiness = r;
                decision.generation = readyGen;
                RemovePendingUpTo(use, target, tolerance);
                return decision;
            }

            if (state.committedLease &&
                readyGen < state.committedGeneration.value_or(0)) {
                // Source reported a rewind; never accept stale generation.
                decision.action = CommitAction::HoldPrevious;
                decision.readiness = r;
                decision.generation = state.committedGeneration.value_or(0);
                _stats.holdPreviousCount++;
                return decision;
            }

            FrameLease acquired;
            Readiness ar = use.source->TryAcquire(request, &acquired);
            if (acquired.IsValid() || ar.HasUsableFrame() || ar.state == ReadinessState::Ready ||
                ar.state == ReadinessState::Stale) {
                r = ar;
                state.lastReadiness = ar;
            } else {
                // TryAcquire declined; use the richer state for fallback.
                r = ar.state == ReadinessState::Unavailable ? r : ar;
                state.lastReadiness = r;
            }

            if (acquired.IsValid()) {
                RecordAcquiredLease();
                const bool planesOk = HasAllPlanes(acquired, state.requiredPlanes);
                const bool leaseUsable = ar.state == ReadinessState::Ready ||
                    (ar.state == ReadinessState::Stale && IsStaleAccepted(
                        ar, request, state.fallback, use.capabilities, target));

                if (!planesOk || !leaseUsable ||
                    acquired.generation == 0 ||
                    (state.committedLease && acquired.generation <
                        state.committedGeneration.value_or(0))) {
                    // Reject duplicate/invalid lease immediately.
                    acquired.Release();
                    RecordReleasedLease();
                    if (!planesOk) {
                        r.state = ReadinessState::Failed;
                        r.reason = "acquired lease lacks required plane role(s)";
                        state.lastReadiness = r;
                        decision.diagnostic.code = DiagnosticCodes::UnsupportedPlane;
                        decision.diagnostic.message = r.reason;
                    }
                } else if (state.committedLease &&
                           acquired.generation == state.committedGeneration) {
                    // Same generation: no visible change.
                    acquired.Release();
                    RecordReleasedLease();
                    decision.action = CommitAction::NoChange;
                    decision.readiness = ar;
                    decision.generation = acquired.generation;
                    return decision;
                } else {
                    // Adopt the new lease, retiring the old one until GPU
                    // completion is signaled.
                    auto leasePtr =
                        std::make_shared<FrameLease>(std::move(acquired));
                    if (state.committedLease) {
                        state.retiringLeases.push_back(state.committedLease);
                    }
                    state.committedLease = leasePtr;
                    state.committedGeneration = leasePtr->generation;
                    state.fallbackVisible = false;
                    state.failedState = false;
                    state.sourceFailureReported = false;
                    state.hasNotReadySince = false;
                    state.prerollTracking = false;
                    state.prerollMissReported = false;
                    state.lateReported = false;

                    RemovePendingUpTo(use, target, tolerance);
                    _stats.bindNewLeaseCount++;
                    decision.action = CommitAction::BindNewLease;
                    decision.readiness = ar;
                    decision.generation = leasePtr->generation;
                    decision.lease = leasePtr;
                    if (ar.state == ReadinessState::Stale) {
                        ++_stats.staleFrameUsedCount;
                        decision.diagnostic.code =
                            DiagnosticCodes::StaleFrameUsed;
                        decision.diagnostic.message =
                            "live source returned a stale frame within tolerance";
                        decision.diagnostic.error = false;
                    }
                    return decision;
                }
            } else {
                // No lease was produced despite readiness; fall through to
                // not-ready policy using the latest readiness snapshot.
                if (r.state == ReadinessState::Ready) {
                    r.state = ReadinessState::Pending;
                    r.reason = "TryAcquire produced no frame lease";
                    state.lastReadiness = r;
                }
            }
        } else {
            // Not ready / not usable; ensure any failed state is recorded.
            if (r.state == ReadinessState::Failed) {
                ApplySourceFailureBookkeeping(state);
            }
        }

        ApplyNotReadyDecision(state, r, _context, /*forceFallbackDiagnostic=*/false,
                              &decision);
        return decision;
    }

    void NotifyLeaseComplete(ConsumerHandleId handleId) override
    {
        auto it = _handles.find(handleId);
        if (it == _handles.end()) {
            return;
        }
        ConsumerState &state = it->second;
        for (auto &lease : state.retiringLeases) {
            if (lease) {
                lease->Release();
                RecordReleasedLease();
            }
        }
        state.retiringLeases.clear();
    }

    void Flush(ConsumerHandleId handleId) override
    {
        auto it = _handles.find(handleId);
        if (it == _handles.end()) {
            return;
        }
        ConsumerState &state = it->second;
        SourceUse &use = *state.use;
        ++use.requestEpoch;
        ReleasePendingRequests(state.use, /*countDropped=*/true);
        use.lastPrefetchTarget = NaN();
        const double target = state.hasLastTarget ? state.lastTarget : 0.0;
        if (use.source) {
            use.source->Flush(target);
        }
        state.prerollTracking = true;
        state.prerollStartTime = _context.nowSeconds;
        state.prerollMissReported = false;
        state.lateReported = false;
        state.hasNotReadySince = false;
    }

    SchedulerStats GetStats() const override { return _stats; }

private:
    struct PendingRequest
    {
        double target = 0.0;
        RequestUrgency urgency = RequestUrgency::Background;
        double issuedAt = 0.0;
        uint64_t requestEpoch = 0;
    };

    struct SourceUse
    {
        SourceKey key;
        std::shared_ptr<DynamicTextureSource> source;
        SourceCapabilities capabilities;
        TimingHints hints;
        SubscriptionId subscriptionId = 0;

        std::mutex notifyMutex;
        std::deque<Readiness> notifications;
        std::atomic<bool> hasNotifications{ false };

        std::vector<PendingRequest> pending;
        uint64_t requestEpoch = 0;
        uint64_t sourceEpoch = 0;
        double lastPrefetchTarget = NaN();
        Readiness lastNotification;
        bool everNotified = false;
    };

    enum class VisibleKind
    {
        None,
        Ready,
        HeldPrevious,
        Fallback,
        Failed
    };

    struct ConsumerState
    {
        ConsumerHandleId id = 0;
        SourceKey sourceKey;
        std::shared_ptr<SourceUse> use;
        PlaneMask requiredPlanes = 0;
        PlaneMask optionalPlanes = 0;
        FallbackConfig fallback;

        bool hasLastTarget = false;
        double lastTarget = NaN();
        std::optional<uint64_t> committedGeneration;
        std::shared_ptr<FrameLease> committedLease;
        std::vector<std::shared_ptr<FrameLease>> retiringLeases;
        Readiness lastReadiness;
        VisibleKind visible = VisibleKind::None;
        bool fallbackVisible = false;
        bool failedState = false;
        bool sourceFailureReported = false;
        bool hasNotReadySince = false;
        double notReadySince = 0.0;
        bool prerollTracking = false;
        double prerollStartTime = 0.0;
        bool prerollMissReported = false;
        bool lateReported = false;
    };

    SchedulerConfig _config;
    FrameContext _context;
    bool _hasContext = false;
    ConsumerHandleId _nextHandleId = 1;
    std::map<ConsumerHandleId, ConsumerState> _handles;
    std::map<SourceKey, std::shared_ptr<SourceUse>> _sources;
    SchedulerStats _stats;

    std::shared_ptr<SourceUse> GetOrCreateSourceUse(
        const SourceKey &key,
        const std::shared_ptr<DynamicTextureSource> &source)
    {
        auto found = _sources.find(key);
        if (found != _sources.end()) {
            return found->second;
        }
        auto use = std::make_shared<SourceUse>();
        use->key = key;
        use->source = source;
        use->capabilities = source->GetCapabilities();
        use->hints = source->GetTimingHints();

        std::weak_ptr<SourceUse> weakUse = use;
        use->subscriptionId = source->Subscribe(
            [weakUse](const Readiness &readiness) {
                if (std::shared_ptr<SourceUse> locked = weakUse.lock()) {
                    std::lock_guard<std::mutex> lock(locked->notifyMutex);
                    locked->notifications.push_back(readiness);
                    locked->hasNotifications.store(true, std::memory_order_release);
                }
            });
        _sources.emplace(key, use);
        return use;
    }

    void DrainNotifications(const std::shared_ptr<SourceUse> &use)
    {
        if (!use || !use->hasNotifications.load(std::memory_order_acquire)) {
            return;
        }
        std::lock_guard<std::mutex> lock(use->notifyMutex);
        while (!use->notifications.empty()) {
            use->lastNotification = use->notifications.front();
            use->everNotified = true;
            use->notifications.pop_front();
        }
        use->hasNotifications.store(false, std::memory_order_release);
    }

    double TargetForHandle(const ConsumerState &state) const
    {
        double target = _context.defaultTargetTime;
        _context.FindTargetForSource(state.sourceKey, &target);
        return target;
    }

    double LeadSeconds(const SourceUse &use) const
    {
        return std::max(
            use.hints.latency.SafeLeadSeconds(),
            use.hints.GetPrerollLeadSeconds(use.capabilities.nominalFrameRate));
    }

    AcquireRequest BuildRequest(
        const ConsumerState &state,
        const SourceUse &use,
        const FrameContext &context,
        double target,
        double tolerance) const
    {
        AcquireRequest request;
        request.targetTime = target;
        request.acceptableRange.start = target - tolerance;
        request.acceptableRange.end = target + tolerance;
        if (IsLiveMode(use.capabilities)) {
            request.timeSelection = TimeSelection::Latest;
        } else if (tolerance > 0.0) {
            request.timeSelection = TimeSelection::NearestWithinTolerance;
        } else {
            request.timeSelection = TimeSelection::Exact;
        }
        request.urgency = RequestUrgency::RenderCritical;
        request.deadlineSecondsFromNow = context.frameDeadlineSecondsFromNow;
        request.preferredProxyLevel = context.preferredProxyLevel;
        request.planeMask = state.requiredPlanes | state.optionalPlanes;
        return request;
    }

    bool IsReadinessUsable(
        const Readiness &r,
        const AcquireRequest &request,
        const FallbackConfig &fallback,
        const SourceCapabilities &caps,
        double target,
        double tolerance) const
    {
        if (!r.HasUsableFrame()) {
            return false;
        }
        const double frameTime = *r.frameTime;
        const MediaRange &validRange = *r.validRange;
        if (validRange.IsEmpty()) {
            return false;
        }
        if (r.state == ReadinessState::Ready) {
            if (!request.acceptableRange.Contains(frameTime, kEps)) {
                return false;
            }
            if (!validRange.Contains(target, tolerance + kEps)) {
                return false;
            }
            return true;
        }
        if (r.state == ReadinessState::Stale) {
            return IsStaleAccepted(r, request, fallback, caps, target);
        }
        return false;
    }

    bool IsStaleAccepted(
        const Readiness &r,
        const AcquireRequest &request,
        const FallbackConfig &fallback,
        const SourceCapabilities &caps,
        double target) const
    {
        if (request.timeSelection != TimeSelection::Latest ||
            !fallback.allowStale || !r.frameTime || !r.validRange) {
            return false;
        }
        const double maxStaleSeconds = fallback.maxStaleSeconds > 0.0
            ? fallback.maxStaleSeconds
            : caps.staleToleranceSeconds;
        if (maxStaleSeconds < 0.0) {
            return false;
        }
        if (std::fabs(*r.frameTime - target) > maxStaleSeconds + kEps) {
            return false;
        }
        return r.validRange->Contains(*r.frameTime, kEps);
    }

    bool MaybeIssuePrefetch(
        ConsumerState &state,
        SourceUse &use,
        AcquireRequest &request,
        double nowSeconds)
    {
        const double tolerance = std::max(0.0, _context.defaultTolerance);
        // Coalesce against existing pending request for same target/epoch.
        for (PendingRequest &pending : use.pending) {
            if (pending.requestEpoch == use.requestEpoch &&
                std::fabs(pending.target - request.targetTime) <=
                    std::max(tolerance, kEps)) {
                if (static_cast<int>(request.urgency) >
                    static_cast<int>(pending.urgency)) {
                    pending.urgency = request.urgency;
                    request.urgency = pending.urgency;
                }
                ++_stats.requestsCoalesced;
                return false;
            }
        }
        if (!std::isnan(use.lastPrefetchTarget) &&
            std::fabs(use.lastPrefetchTarget - request.targetTime) <=
                std::max(tolerance, kEps) &&
            use.pending.empty() && request.urgency == RequestUrgency::Preroll) {
            // Already prefetched this exact future target and no pending
            // record remains; avoid repeating every frame.
            ++_stats.requestsCoalesced;
            return false;
        }

        const uint32_t maxInFlight = ComputeMaxInFlight(state, use);
        if (maxInFlight > 0) {
            while (use.pending.size() >= maxInFlight) {
                // Drop lowest priority request if it has lower/equal urgency.
                size_t dropIdx = use.pending.size();
                RequestUrgency lowest = RequestUrgency::RenderCritical;
                for (size_t i = 0; i < use.pending.size(); ++i) {
                    if (static_cast<int>(use.pending[i].urgency) <
                        static_cast<int>(lowest)) {
                        lowest = use.pending[i].urgency;
                        dropIdx = i;
                    }
                }
                if (dropIdx == use.pending.size() ||
                    static_cast<int>(lowest) > static_cast<int>(request.urgency)) {
                    ++_stats.requestsDropped;
                    if (request.urgency == RequestUrgency::RenderCritical) {
                        ++_stats.leaseStarvationCount;
                    }
                    return false;
                }
                use.pending.erase(use.pending.begin() + dropIdx);
                ++_stats.requestsDropped;
            }
        }

        PendingRequest pending;
        pending.target = request.targetTime;
        pending.urgency = request.urgency;
        pending.issuedAt = nowSeconds;
        pending.requestEpoch = use.requestEpoch;
        use.pending.push_back(pending);

        if (use.source) {
            use.source->Prefetch(request);
        }
        use.lastPrefetchTarget = request.targetTime;
        ++_stats.prefetchIssued;
        return true;
    }

    uint32_t ComputeMaxInFlight(
        const ConsumerState & /*state*/, const SourceUse &use) const
    {
        uint32_t limit = 0;
        if (_config.maxInFlightRequests && *_config.maxInFlightRequests > 0) {
            limit = *_config.maxInFlightRequests;
        }
        if (use.capabilities.maxInFlightRequests > 0) {
            limit = limit == 0 ? use.capabilities.maxInFlightRequests
                               : std::min(limit, use.capabilities.maxInFlightRequests);
        }
        return limit;
    }

    void RemovePendingUpTo(
        const SourceUse &use, double target, double tolerance)
    {
        auto &pending = const_cast<SourceUse &>(use).pending;
        const double limit = target + std::max(tolerance, kEps);
        pending.erase(
            std::remove_if(pending.begin(), pending.end(),
                [limit](const PendingRequest &p) {
                    return p.target <= limit;
                }),
            pending.end());
    }

    void ReleasePendingRequests(
        const std::shared_ptr<SourceUse> &use, bool countDropped)
    {
        if (!use) {
            return;
        }
        if (countDropped) {
            _stats.requestsDropped += use->pending.size();
        }
        use->pending.clear();
    }

    void ApplySourceFailureBookkeeping(ConsumerState &state)
    {
        if (!state.sourceFailureReported) {
            state.sourceFailureReported = true;
            ++_stats.sourceFailedCount;
        }
    }

    void ApplyNotReadyDecision(
        ConsumerState &state,
        const Readiness &r,
        const FrameContext &context,
        bool forceFallbackDiagnostic,
        CommitDecision *decision)
    {
        const bool hasCommitted = bool(state.committedLease);
        const FallbackPolicy policy = state.fallback.policy;

        // Attempt failure handling policy first.
        if (r.state == ReadinessState::Failed && policy == FallbackPolicy::Fail) {
            RetireCommittedLease(state);
            state.fallbackVisible = false;
            if (state.visible == VisibleKind::Failed) {
                decision->action = CommitAction::NoChange;
                decision->readiness = r;
                return;
            }
            state.failedState = true;
            state.visible = VisibleKind::Failed;
            decision->action = CommitAction::Failed;
            decision->readiness = r;
            if (!decision->diagnostic.IsValid()) {
                decision->diagnostic.code = DiagnosticCodes::SourceFailed;
                decision->diagnostic.message =
                    r.reason.empty() ? "dynamic texture source failed" : r.reason;
            }
            return;
        }

        // Determine whether held previous frame is allowed.
        bool canHold = false;
        if (hasCommitted) {
            switch (policy) {
                case FallbackPolicy::HoldLastReady:
                    canHold = true;
                    break;
                case FallbackPolicy::HoldThenFallback:
                    if (!state.hasNotReadySince) {
                        state.hasNotReadySince = true;
                        state.notReadySince = context.nowSeconds;
                    }
                    canHold = (context.nowSeconds - state.notReadySince) +
                        kEps < state.fallback.fallbackAfterSeconds;
                    break;
                case FallbackPolicy::FallbackImmediately:
                case FallbackPolicy::Fail:
                    canHold = false;
                    break;
            }
        }

        if (canHold) {
            if (state.visible != VisibleKind::HeldPrevious) {
                state.visible = VisibleKind::HeldPrevious;
                ++_stats.holdPreviousCount;
            }
            decision->action = CommitAction::HoldPrevious;
            decision->readiness = r;
            decision->generation = state.committedGeneration.value_or(0);
            if (!decision->diagnostic.IsValid() &&
                (r.state == ReadinessState::Failed ||
                 forceFallbackDiagnostic)) {
                decision->diagnostic.code =
                    r.state == ReadinessState::Failed
                        ? DiagnosticCodes::SourceFailed
                        : DiagnosticCodes::UnsupportedPlane;
                decision->diagnostic.message = r.reason;
            }
            // Late/preroll diagnostics.
            if (context.frameDeadlineSecondsFromNow &&
                *context.frameDeadlineSecondsFromNow <= 0.0 &&
                !state.lateReported) {
                state.lateReported = true;
                ++_stats.lateFrameCount;
                if (!decision->diagnostic.IsValid()) {
                    decision->diagnostic.code = DiagnosticCodes::LateFrame;
                    decision->diagnostic.message =
                        "render deadline passed while holding previous frame";
                    decision->diagnostic.error = false;
                }
            }
            return;
        }

        if (policy == FallbackPolicy::Fail) {
            RetireCommittedLease(state);
            state.fallbackVisible = false;
            if (state.visible == VisibleKind::Failed) {
                decision->action = CommitAction::NoChange;
                decision->readiness = r;
                return;
            }
            state.failedState = true;
            state.visible = VisibleKind::Failed;
            decision->action = CommitAction::Failed;
            decision->readiness = r;
            decision->diagnostic.code = DiagnosticCodes::SourceFailed;
            decision->diagnostic.message =
                r.reason.empty() ? "dynamic texture source failed" : r.reason;
            return;
        }

        // Fallback route: retire any previous committed frame (if policy
        // transitioned away from holding) and show fallback once.
        RetireCommittedLease(state);
        state.failedState = false;
        if (state.fallbackVisible) {
            decision->action = CommitAction::NoChange;
            decision->readiness = r;
            return;
        }
        state.fallbackVisible = true;
        state.visible = VisibleKind::Fallback;
        ++_stats.fallbackUsedCount;
        decision->action = CommitAction::ShowFallback;
        decision->readiness = r;
        if (!decision->diagnostic.IsValid() &&
            (state.fallback.fallbackDiagnosticOnUse ||
             forceFallbackDiagnostic || r.state == ReadinessState::Failed)) {
            decision->diagnostic.code =
                forceFallbackDiagnostic ? DiagnosticCodes::UnsupportedPlane
                                        : DiagnosticCodes::FallbackUsed;
            decision->diagnostic.message =
                r.reason.empty() ? "dynamic texture fallback activated"
                                 : r.reason;
            decision->diagnostic.error = false;
        }
        if (context.frameDeadlineSecondsFromNow &&
            *context.frameDeadlineSecondsFromNow <= 0.0 &&
            !state.lateReported) {
            state.lateReported = true;
            ++_stats.lateFrameCount;
        }
    }

    void RetireCommittedLease(ConsumerState &state)
    {
        if (state.committedLease) {
            state.retiringLeases.push_back(state.committedLease);
            state.committedLease.reset();
        }
        state.committedGeneration.reset();
    }

    void ReleaseRetiringLeases(ConsumerState &state)
    {
        for (auto &lease : state.retiringLeases) {
            if (lease) {
                lease->Release();
                RecordReleasedLease();
            }
        }
        state.retiringLeases.clear();
    }

    void ReleaseAllLeases(ConsumerState &state)
    {
        ReleaseRetiringLeases(state);
        if (state.committedLease) {
            state.committedLease->Release();
            RecordReleasedLease();
            state.committedLease.reset();
        }
        state.committedGeneration.reset();
    }

    void RecordAcquiredLease()
    {
        ++_stats.leasesAcquired;
        ++_stats.leasesOutstanding;
    }

    void RecordReleasedLease()
    {
        ++_stats.leasesReleased;
        if (_stats.leasesOutstanding > 0) {
            --_stats.leasesOutstanding;
        }
    }
};

} // namespace

std::unique_ptr<DynamicTextureScheduler> CreateDynamicTextureScheduler(
    const SchedulerConfig &config)
{
    return std::make_unique<SessionDynamicTextureScheduler>(config);
}

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE
