//
// Copyright 2026
//
#ifndef USD_DYNAMIC_TEXTURES_HOST_SCENE_INDEX_PLUGIN_H
#define USD_DYNAMIC_TEXTURES_HOST_SCENE_INDEX_PLUGIN_H

#include "pxr/pxr.h"
#include "pxr/imaging/hd/sceneIndexPlugin.h"

PXR_NAMESPACE_OPEN_SCOPE

/// Pure-passthrough Hydra scene index plugin observing HdSceneGlobalsSchema
/// currentFrame/timeCodesPerSecond and forwarding stage-time changes to the
/// exploration host session(s).
class HdDynamicTextureHostSceneIndexPlugin final : public HdSceneIndexPlugin
{
public:
    HdDynamicTextureHostSceneIndexPlugin();

protected:
    HdSceneIndexBaseRefPtr _AppendSceneIndex(
        const HdSceneIndexBaseRefPtr &inputScene,
        const HdContainerDataSourceHandle &inputArgs) override;
};

PXR_NAMESPACE_CLOSE_SCOPE

#endif
