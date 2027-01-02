//
// Copyright 2026
//
#include "DynamicTextureHost.h"

#include "usdDynamicTextures/FileVideoProvider.h"
#include "usdDynamicTextures/HdStSession.h"

#include "pxr/imaging/hdSt/resourceRegistry.h"

#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

namespace {

struct HostSessionState
{
    std::mutex mutex;
    std::map<HdStResourceRegistry *, std::shared_ptr<HdDynamicTextureSession>>
        sessions;
};

HostSessionState &GetHostSessionState()
{
    static HostSessionState state;
    return state;
}

std::shared_ptr<HdDynamicTextureSession> InstallHostSession(
    HdStResourceRegistry *registry)
{
    if (!registry) {
        return nullptr;
    }
    HostSessionState &state = GetHostSessionState();
    std::lock_guard<std::mutex> lock(state.mutex);
    auto it = state.sessions.find(registry);
    if (it != state.sessions.end()) {
        return it->second;
    }
    auto session = CreateHdDynamicTextureSession();
    RegisterFileVideoProvider(session->GetRegistry());
    FrameContext context;
    context.defaultTargetTime = 0.0;
    context.nowSeconds = 0.0;
    context.defaultTolerance = 1.0 / 48.0;
    context.playing = true;
    context.playbackRate = 1.0;
    session->SetFrameContext(context);
    registry->SetDynamicTextureResolver(session->GetResolver());
    state.sessions.emplace(registry, session);
    return session;
}

} // namespace

extern "C" void DynTexInstallHostResolver(HdStResourceRegistry *registry)
{
    InstallHostSession(registry);
}

void HdDynamicTextureHostUpdateStageTime(
    double currentFrame,
    double timeCodesPerSecond)
{
    if (!std::isfinite(currentFrame)) {
        return;
    }
    double tcps = timeCodesPerSecond;
    if (!std::isfinite(tcps) || tcps <= 0.0 || tcps > 10000.0) {
        tcps = 24.0;
    }
    const double targetSeconds = currentFrame / tcps;
    const double tolerance = 0.5 / tcps;

    HostSessionState &state = GetHostSessionState();
    std::vector<std::shared_ptr<HdDynamicTextureSession>> sessions;
    {
        std::lock_guard<std::mutex> lock(state.mutex);
        sessions.reserve(state.sessions.size());
        for (const auto &entry : state.sessions) {
            sessions.push_back(entry.second);
        }
    }
    for (const std::shared_ptr<HdDynamicTextureSession> &session : sessions) {
        FrameContext context = session->GetFrameContext();
        context.defaultTargetTime = targetSeconds;
        context.nowSeconds = targetSeconds;
        context.defaultTolerance = tolerance;
        context.playing = true;
        context.playbackRate = 1.0;
        session->SetFrameContext(context);
    }
}

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE
