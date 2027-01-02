//
// Copyright 2026
//
// Exploration host bridge for stock usdview/usdrecord: creates a
// session-scoped dynamic texture session, registers the file-video provider,
// installs the resolver on an HdSt resource registry, and updates the
// session FrameContext from HdSceneGlobalsSchema currentFrame/TCPS.
#ifndef USD_DYNAMIC_TEXTURES_HOST_H
#define USD_DYNAMIC_TEXTURES_HOST_H

#include "pxr/pxr.h"

PXR_NAMESPACE_OPEN_SCOPE
class HdStResourceRegistry;

extern "C" {
/// Exported C installation entry point discovered by the live hdSt host hook
/// when DYNTEX_HOST_BRIDGE_PLUGIN is set.
__attribute__((visibility("default")))
void DynTexInstallHostResolver(HdStResourceRegistry *registry);
}

namespace UsdDynamicTextures {
/// Update all host sessions created by DynTexInstallHostResolver with stage
/// time mapped by timeCodesPerSecond. Called by
/// HdDynamicTextureHostSceneIndexPlugin on currentFrame/TCPS changes.
void HdDynamicTextureHostUpdateStageTime(
    double currentFrame,
    double timeCodesPerSecond);
} // namespace UsdDynamicTextures

PXR_NAMESPACE_CLOSE_SCOPE

#endif
