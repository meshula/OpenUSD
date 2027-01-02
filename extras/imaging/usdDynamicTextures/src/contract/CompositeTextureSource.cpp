//
// Copyright 2026
//
#include "usdDynamicTextures/CompositeTextureSource.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

namespace {

constexpr double kEps = 1e-9;

bool IsUsableState(ReadinessState state)
{
    return state == ReadinessState::Ready || state == ReadinessState::Stale;
}

MediaRange IntersectRanges(const MediaRange &a, const MediaRange &b)
{
    MediaRange out;
    if (a.start && b.start) {
        out.start = std::max(*a.start, *b.start);
    } else if (a.start) {
        out.start = a.start;
    } else if (b.start) {
        out.start = b.start;
    }
    if (a.end && b.end) {
        out.end = std::min(*a.end, *b.end);
    } else if (a.end) {
        out.end = a.end;
    } else if (b.end) {
        out.end = b.end;
    }
    return out;
}

std::string DoubleKey(double value)
{
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.17g", value);
    return buffer;
}

class CompositeLeaseToken final : public LeaseReleaseToken
{
public:
    explicit CompositeLeaseToken(
        std::vector<std::shared_ptr<FrameLease>> childLeases)
        : _childLeases(std::move(childLeases))
    {
    }
    void Release() noexcept override
    {
        for (auto &lease : _childLeases) {
            if (lease) {
                lease->Release();
            }
        }
        _childLeases.clear();
    }
private:
    std::vector<std::shared_ptr<FrameLease>> _childLeases;
};

} // namespace

CompositeDynamicTextureSource::CompositeDynamicTextureSource(
    SourceKey key,
    std::vector<CompositeChild> children)
    : _key(std::move(key))
    , _children(std::move(children))
{
    _children.erase(
        std::remove_if(_children.begin(), _children.end(),
            [](const CompositeChild &child) { return !child.source; }),
        _children.end());
}

CompositeDynamicTextureSource::~CompositeDynamicTextureSource()
{
    std::vector<std::vector<SubscriptionId>> allChildIds;
    {
        std::lock_guard<std::mutex> lock(_callbackMutex);
        for (const auto &entry : _childSubscriptions) {
            allChildIds.push_back(entry.second);
        }
    }
    for (const auto &childIds : allChildIds) {
        for (size_t j = 0;
             j < childIds.size() && j < _children.size(); ++j) {
            if (_children[j].source) {
                _children[j].source->Unsubscribe(childIds[j]);
            }
        }
    }
}

SourceCapabilities CompositeDynamicTextureSource::GetCapabilities() const
{
    SourceCapabilities caps;
    caps.kind = SourceKind::Composite;
    caps.seekable = true;
    caps.deterministic = true;
    caps.realtime = false;
    caps.latestFrameOnly = false;
    caps.timeBase = TimeBase{ 1.0, "seconds" };
    caps.planes = 0;
    caps.maxInFlightRequests = 0;
    caps.maxInFlightFrames = 0;

    bool firstTimeBase = true;
    bool firstFrameRate = true;
    double minStale = -1.0;
    uint32_t minRequests = 0;
    uint32_t minFrames = 0;

    for (const CompositeChild &child : _children) {
        if (!child.source) {
            continue;
        }
        const SourceCapabilities c = child.source->GetCapabilities();
        if (firstTimeBase) {
            caps.timeBase = c.timeBase;
            firstTimeBase = false;
        }
        if (firstFrameRate && c.nominalFrameRate > 0.0) {
            caps.nominalFrameRate = c.nominalFrameRate;
            firstFrameRate = false;
        }
        caps.seekable = caps.seekable && c.seekable;
        caps.deterministic = caps.deterministic && c.deterministic;
        caps.realtime = caps.realtime || c.realtime;
        caps.latestFrameOnly = caps.latestFrameOnly || c.latestFrameOnly;
        caps.planes |= c.planes;
        for (const PlaneDescriptor &desc : c.planeDescriptors) {
            caps.planeDescriptors.push_back(desc);
        }
        if (child.required) {
            if (minStale < 0.0 || c.staleToleranceSeconds < minStale) {
                minStale = c.staleToleranceSeconds;
            }
            if (c.maxInFlightRequests > 0) {
                minRequests = minRequests == 0
                    ? c.maxInFlightRequests
                    : std::min(minRequests, c.maxInFlightRequests);
            }
            if (c.maxInFlightFrames > 0) {
                minFrames = minFrames == 0
                    ? c.maxInFlightFrames
                    : std::min(minFrames, c.maxInFlightFrames);
            }
        }
        for (const ProxyLevel &level : c.proxyLadder) {
            bool exists = false;
            for (const ProxyLevel &existing : caps.proxyLadder) {
                if (existing.level == level.level) {
                    exists = true;
                    break;
                }
            }
            if (!exists) {
                caps.proxyLadder.push_back(level);
            }
        }
        if (child.required || caps.supportedBackends.empty()) {
            caps.supportedBackends = c.supportedBackends;
        }
    }
    caps.staleToleranceSeconds = std::max(0.0, minStale);
    caps.maxInFlightRequests = minRequests;
    caps.maxInFlightFrames = minFrames;
    return caps;
}

TimingHints CompositeDynamicTextureSource::GetTimingHints() const
{
    TimingHints hints;
    hints.latency.minSeconds = 0.0;
    hints.latency.typicalSeconds = 0.0;
    hints.latency.maxSeconds = 0.0;
    hints.seekLatencySeconds = 0.0;
    hints.preroll.seconds = 0.0;
    hints.preroll.frames = 0;
    hints.preroll.keyframeIntervalSeconds = 0.0;
    hints.preferredLookaheadSeconds = 0.0;

    bool anyBytes = false;
    size_t sumBytes = 0;
    bool anyFrames = false;
    uint32_t maxFrames = 0;
    for (const CompositeChild &child : _children) {
        if (!child.source) {
            continue;
        }
        const TimingHints h = child.source->GetTimingHints();
        hints.latency.minSeconds =
            std::max(hints.latency.minSeconds, h.latency.minSeconds);
        hints.latency.typicalSeconds =
            std::max(hints.latency.typicalSeconds, h.latency.typicalSeconds);
        hints.latency.maxSeconds =
            std::max(hints.latency.maxSeconds, h.latency.maxSeconds);
        hints.seekLatencySeconds =
            std::max(hints.seekLatencySeconds, h.seekLatencySeconds);
        hints.preroll.seconds =
            std::max(hints.preroll.seconds, h.preroll.seconds);
        hints.preroll.frames =
            std::max(hints.preroll.frames, h.preroll.frames);
        hints.preroll.keyframeIntervalSeconds =
            std::max(hints.preroll.keyframeIntervalSeconds,
                     h.preroll.keyframeIntervalSeconds);
        hints.preferredLookaheadSeconds =
            std::max(hints.preferredLookaheadSeconds,
                     h.preferredLookaheadSeconds);
        if (h.cache.maxBytesInFlight) {
            anyBytes = true;
            sumBytes += *h.cache.maxBytesInFlight;
        }
        if (h.cache.recommendedCacheBytes) {
            anyBytes = true;
            sumBytes += *h.cache.recommendedCacheBytes;
        }
        if (h.cache.recommendedCacheFrames) {
            anyFrames = true;
            maxFrames = std::max(maxFrames, *h.cache.recommendedCacheFrames);
        }
        if (!hints.preferredProxyLevel && h.preferredProxyLevel) {
            hints.preferredProxyLevel = h.preferredProxyLevel;
        }
    }
    if (anyBytes) {
        hints.cache.maxBytesInFlight = sumBytes;
        hints.cache.recommendedCacheBytes = sumBytes;
    }
    if (anyFrames) {
        hints.cache.recommendedCacheFrames = maxFrames;
    }
    return hints;
}

std::string CompositeDynamicTextureSource::MakeContentKey(
    const std::vector<Readiness> &childReadiness) const
{
    std::string key;
    for (size_t i = 0; i < childReadiness.size() && i < _children.size(); ++i) {
        const Readiness &r = childReadiness[i];
        key += std::to_string(static_cast<int>(_children[i].role));
        key += ":";
        key += std::to_string(static_cast<int>(r.state));
        key += ":";
        key += std::to_string(r.generation);
        key += ":";
        if (r.frameTime) {
            key += DoubleKey(*r.frameTime);
        }
        key += ":";
        if (_children[i].required) {
            key += "R";
        } else {
            key += "O";
        }
        key += "|";
    }
    return key;
}

uint64_t CompositeDynamicTextureSource::PredictGeneration(
    const std::vector<Readiness> &childReadiness) const
{
    std::lock_guard<std::mutex> lock(_mutex);
    const std::string key = MakeContentKey(childReadiness);
    if (!key.empty() && key == _lastContentKey && _lastGeneration > 0) {
        return _lastGeneration;
    }
    return _lastGeneration + 1;
}

Readiness CompositeDynamicTextureSource::AggregateState(
    const std::vector<Readiness> &childReadiness,
    double targetTime,
    const MediaRange &) const
{
    Readiness result;
    bool anyRequired = false;
    bool requiredFailed = false;
    bool requiredPending = false;
    bool requiredPrerolling = false;
    bool requiredIdle = false;
    bool requiredUnavailable = false;
    bool requiredStale = false;
    bool providedFrame = false;
    MediaRange intersection;
    std::string firstReason;

    for (size_t i = 0; i < childReadiness.size() && i < _children.size(); ++i) {
        if (!_children[i].required) {
            continue;
        }
        anyRequired = true;
        const Readiness &r = childReadiness[i];
        if (r.state == ReadinessState::Failed) {
            requiredFailed = true;
            if (firstReason.empty()) {
                firstReason = r.reason;
            }
        } else if (r.state == ReadinessState::Pending) {
            requiredPending = true;
        } else if (r.state == ReadinessState::Prerolling) {
            requiredPrerolling = true;
        } else if (r.state == ReadinessState::Idle) {
            requiredIdle = true;
        } else if (r.state == ReadinessState::Unavailable) {
            requiredUnavailable = true;
        } else if (r.state == ReadinessState::Stale) {
            requiredStale = true;
        }
        if (IsUsableState(r.state) && r.frameTime && r.validRange) {
            if (!providedFrame) {
                result.frameTime = r.frameTime;
                intersection = *r.validRange;
                providedFrame = true;
            } else {
                intersection = IntersectRanges(intersection, *r.validRange);
            }
        }
    }

    if (!anyRequired) {
        result.state = ReadinessState::Unavailable;
        result.reason = "composite has no required children";
        return result;
    }
    if (requiredFailed) {
        result.state = ReadinessState::Failed;
        result.reason = firstReason.empty() ? "required composite child failed"
                                            : firstReason;
    } else if (requiredUnavailable) {
        result.state = ReadinessState::Unavailable;
    } else if (requiredPending) {
        result.state = ReadinessState::Pending;
    } else if (requiredPrerolling) {
        result.state = ReadinessState::Prerolling;
    } else if (requiredIdle) {
        result.state = ReadinessState::Idle;
    } else if (requiredStale) {
        result.state = ReadinessState::Stale;
    } else {
        result.state = ReadinessState::Ready;
    }
    if (providedFrame && IsUsableState(result.state)) {
        if (intersection.IsEmpty()) {
            result.state = ReadinessState::Pending;
            result.reason = "required child validity ranges do not intersect";
            result.frameTime.reset();
            return result;
        }
        result.validRange = intersection;
    }
    (void)targetTime;
    return result;
}

Readiness CompositeDynamicTextureSource::BuildReadiness(
    const AcquireRequest &request,
    const std::vector<Readiness> &childReadiness) const
{
    Readiness result = AggregateState(childReadiness, request.targetTime,
                                      request.acceptableRange);
    result.generation = PredictGeneration(childReadiness);
    return result;
}

Readiness CompositeDynamicTextureSource::GetReadiness(
    double targetTime,
    const MediaRange &acceptableRange) const
{
    std::vector<Readiness> childReadiness;
    childReadiness.reserve(_children.size());
    for (const CompositeChild &child : _children) {
        childReadiness.push_back(
            child.source->GetReadiness(targetTime, acceptableRange));
    }
    Readiness result = AggregateState(childReadiness, targetTime,
                                      acceptableRange);
    result.generation = PredictGeneration(childReadiness);
    return result;
}

void CompositeDynamicTextureSource::Prefetch(const AcquireRequest &request)
{
    for (const CompositeChild &child : _children) {
        AcquireRequest childReq = request;
        childReq.planeMask = PlaneMaskFromRole(child.role);
        child.source->Prefetch(childReq);
    }
}

Readiness CompositeDynamicTextureSource::TryAcquire(
    const AcquireRequest &request,
    FrameLease *outLease)
{
    std::vector<Readiness> childReadiness;
    childReadiness.reserve(_children.size());
    std::vector<std::shared_ptr<FrameLease>> acquiredLeases;
    std::vector<PlanePayload> combinedPlanes;
    bool failedRequired = false;
    size_t requiredLeaseCount = 0;

    auto releaseAcquired = [&acquiredLeases]() {
        for (auto &lease : acquiredLeases) {
            if (lease) {
                lease->Release();
            }
        }
        acquiredLeases.clear();
    };

    for (const CompositeChild &child : _children) {
        if (!child.source) {
            continue;
        }
        AcquireRequest childReq = request;
        childReq.planeMask = PlaneMaskFromRole(child.role);
        FrameLease childLease;
        Readiness ar = child.source->TryAcquire(childReq, &childLease);
        if (ar.state == ReadinessState::Ready ||
            ar.state == ReadinessState::Stale) {
            if (!childLease.IsValid()) {
                // Usable readiness without lease -> re-query readiness.
                ar = child.source->GetReadiness(
                    request.targetTime, request.acceptableRange);
            }
        }
        childReadiness.push_back(ar);
        const bool usable = IsUsableState(ar.state) && childLease.IsValid();
        if (!usable) {
            if (child.required && ar.state == ReadinessState::Failed) {
                failedRequired = true;
            }
            continue;
        }
        auto leasePtr = std::make_shared<FrameLease>(std::move(childLease));
        for (const PlanePayload &plane : leasePtr->planes) {
            if (plane.IsValid() &&
                (HasPlane(request.planeMask, plane.descriptor.role) ||
                 plane.descriptor.role == child.role)) {
                combinedPlanes.push_back(plane);
            }
        }
        acquiredLeases.push_back(leasePtr);
        if (child.required) {
            ++requiredLeaseCount;
        }
    }

    Readiness result = AggregateState(childReadiness, request.targetTime,
                                      request.acceptableRange);
    if (failedRequired) {
        result.state = ReadinessState::Failed;
    }

    // Required child leases must all be present.
    size_t requiredTotal = 0;
    for (size_t i = 0; i < _children.size(); ++i) {
        if (_children[i].required) {
            ++requiredTotal;
        }
    }
    const bool allRequiredUsable =
        requiredTotal > 0 && requiredLeaseCount == requiredTotal;

    if (!allRequiredUsable || acquiredLeases.empty() ||
        result.state == ReadinessState::Failed ||
        !IsUsableState(result.state)) {
        releaseAcquired();
        result.generation = PredictGeneration(childReadiness);
        return result;
    }

    MediaRange intersection;
    bool haveIntersection = false;
    double frameTime = request.targetTime;
    bool haveFrameTime = false;
    for (const auto &lease : acquiredLeases) {
        if (!haveIntersection) {
            intersection = lease->validRange;
            haveIntersection = true;
        } else {
            intersection = IntersectRanges(intersection, lease->validRange);
        }
        if (!haveFrameTime) {
            frameTime = lease->frameTime;
            haveFrameTime = true;
        }
    }
    if (haveIntersection && intersection.IsEmpty()) {
        releaseAcquired();
        result.state = ReadinessState::Pending;
        result.reason = "composite child validity ranges do not intersect";
        result.frameTime.reset();
        result.validRange.reset();
        result.generation = PredictGeneration(childReadiness);
        return result;
    }

    const std::string key = MakeContentKey(childReadiness);
    uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (!key.empty() && key == _lastContentKey && _lastGeneration > 0) {
            generation = _lastGeneration;
        } else {
            _lastContentKey = key;
            ++_lastGeneration;
            generation = _lastGeneration;
        }
    }

    FrameLease compositeLease;
    compositeLease.sourceKey = _key;
    compositeLease.frameTime = frameTime;
    compositeLease.validRange = intersection;
    compositeLease.generation = generation;
    compositeLease.planes = std::move(combinedPlanes);
    compositeLease.releaseToken =
        std::make_shared<CompositeLeaseToken>(std::move(acquiredLeases));

    if (outLease) {
        *outLease = std::move(compositeLease);
    }
    result.state = result.state == ReadinessState::Ready
        ? ReadinessState::Ready : ReadinessState::Stale;
    result.frameTime = frameTime;
    result.validRange = intersection;
    result.generation = generation;
    return result;
}

SubscriptionId CompositeDynamicTextureSource::Subscribe(
    ReadinessCallback callback)
{
    SubscriptionId id = 0;
    {
        std::lock_guard<std::mutex> lock(_callbackMutex);
        id = ++_nextSubscription;
        _callbacks.emplace_back(id, callback);
    }
    std::vector<SubscriptionId> childIds;
    for (CompositeChild &child : _children) {
        if (!child.source) {
            continue;
        }
        childIds.push_back(child.source->Subscribe(
            [this](const Readiness &r) {
                std::vector<ReadinessCallback> callbacks;
                {
                    std::lock_guard<std::mutex> lock(_callbackMutex);
                    for (const auto &entry : _callbacks) {
                        callbacks.push_back(entry.second);
                    }
                }
                for (const ReadinessCallback &cb : callbacks) {
                    if (cb) {
                        cb(r);
                    }
                }
            }));
    }
    {
        std::lock_guard<std::mutex> lock(_callbackMutex);
        _childSubscriptions.emplace_back(id, std::move(childIds));
    }
    (void)callback;
    return id;
}

void CompositeDynamicTextureSource::Unsubscribe(SubscriptionId subscriptionId)
{
    std::vector<SubscriptionId> childIds;
    {
        std::lock_guard<std::mutex> lock(_callbackMutex);
        auto cbIt = std::remove_if(
            _callbacks.begin(), _callbacks.end(),
            [subscriptionId](const std::pair<SubscriptionId, ReadinessCallback> &p) {
                return p.first == subscriptionId;
            });
        _callbacks.erase(cbIt, _callbacks.end());
        for (auto it = _childSubscriptions.begin();
             it != _childSubscriptions.end(); ++it) {
            if (it->first == subscriptionId) {
                childIds = it->second;
                _childSubscriptions.erase(it);
                break;
            }
        }
    }
    for (size_t i = 0; i < _children.size() && i < childIds.size(); ++i) {
        if (_children[i].source) {
            _children[i].source->Unsubscribe(childIds[i]);
        }
    }
}

void CompositeDynamicTextureSource::Flush(double newestTargetHint)
{
    for (const CompositeChild &child : _children) {
        child.source->Flush(newestTargetHint);
    }
}

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE
