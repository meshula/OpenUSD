//
// Copyright 2026
//
// Apple Metal bridge: wraps FileVideoProvider CVPixelBuffer/IOSurface planes
// as Hgi textures and computes an RGBA texture for Storm material sampling.
#ifndef USD_DYNAMIC_TEXTURES_HDST_VIDEO_TEXTURE_BRIDGE_H
#define USD_DYNAMIC_TEXTURES_HDST_VIDEO_TEXTURE_BRIDGE_H

#include "pxr/pxr.h"
#include "usdDynamicTextures/DynamicTextureTypes.h"

PXR_NAMESPACE_OPEN_SCOPE
class HdStDynamicUvTextureObject;

namespace UsdDynamicTextures {

/// Import a zero-copy GPU Color/Ycbcr plane lease into textureObject via
/// HgiMetal IOSurface wrapping and submit a YCbCr->RGBA compute conversion.
/// Returns true when textureObject has a valid converted texture.
bool HdStCommitGpuVideoLease(
    HdStDynamicUvTextureObject *textureObject,
    const PlanePayload &plane);

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE

#endif
