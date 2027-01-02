//
// Copyright 2026
//
#ifndef USD_DYNAMIC_TEXTURES_PROBE_SCENE_INDEX_PLUGIN_H
#define USD_DYNAMIC_TEXTURES_PROBE_SCENE_INDEX_PLUGIN_H

#include "pxr/pxr.h"
#include "pxr/imaging/hd/sceneIndexPlugin.h"

PXR_NAMESPACE_OPEN_SCOPE

/// Minimal passthrough scene-index plugin used to verify that this package
/// builds, loads, registers with the Hydra plugin registry, and can be copied
/// over a live OpenUSD install before any contract implementation lands.
class HdDynamicTextureProbeSceneIndexPlugin final : public HdSceneIndexPlugin
{
public:
    HdDynamicTextureProbeSceneIndexPlugin();

protected:
    HdSceneIndexBaseRefPtr _AppendSceneIndex(
        const HdSceneIndexBaseRefPtr &inputScene,
        const HdContainerDataSourceHandle &inputArgs) override;
};

PXR_NAMESPACE_CLOSE_SCOPE

#endif
