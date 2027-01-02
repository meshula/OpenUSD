//
// Copyright 2026
//
// Session-scoped bridge between the dynamic texture contract and hdSt's
// optional dynamic texture resolver hook. Owns a registry and scheduler;
// attach GetResolver() to an HdStResourceRegistry for material texture
// resolution and readiness-driven commits.
#ifndef USD_DYNAMIC_TEXTURES_HDST_SESSION_H
#define USD_DYNAMIC_TEXTURES_HDST_SESSION_H

#include "pxr/pxr.h"
#include "usdDynamicTextures/Api.h"
#include "usdDynamicTextures/DynamicTextureScheduler.h"
#include "pxr/imaging/hdSt/dynamicTextureResolver.h"

#include <memory>

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

class HdDynamicTextureSession
{
public:
    explicit HdDynamicTextureSession(
        const SchedulerConfig &config = SchedulerConfig());
    ~HdDynamicTextureSession();

    HdDynamicTextureSession(const HdDynamicTextureSession &) = delete;
    HdDynamicTextureSession &operator=(const HdDynamicTextureSession &) = delete;

    DynamicTextureRegistry &GetRegistry();
    const DynamicTextureRegistry &GetRegistry() const;
    DynamicTextureScheduler &GetScheduler();
    const DynamicTextureScheduler &GetScheduler() const;

    /// Set the current frame/time context (project/runtime owns target times).
    void SetFrameContext(const FrameContext &context);
    FrameContext GetFrameContext() const;

    /// Resolver hook to attach to HdStResourceRegistry::SetDynamicTextureResolver.
    std::shared_ptr<HdStDynamicTextureResolver> GetResolver() const;

private:
    struct Impl;
    std::shared_ptr<Impl> _impl;
};

USD_DYNAMIC_TEXTURES_EXPORT
std::shared_ptr<HdDynamicTextureSession> CreateHdDynamicTextureSession(
    const SchedulerConfig &config = SchedulerConfig());

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE

#endif
