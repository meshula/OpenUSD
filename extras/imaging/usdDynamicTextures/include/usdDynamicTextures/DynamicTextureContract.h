//
// Copyright 2026
//
// Umbrella header for the idealized dynamic/streaming texture contract.
// See docs/dynamic-texture-contract.md and docs/requirements-matrix.md.
#ifndef USD_DYNAMIC_TEXTURES_DYNAMIC_TEXTURE_CONTRACT_H
#define USD_DYNAMIC_TEXTURES_DYNAMIC_TEXTURE_CONTRACT_H

#include "usdDynamicTextures/Api.h"
#include "usdDynamicTextures/DynamicTextureTypes.h"
#include "usdDynamicTextures/DynamicTextureSource.h"

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

/// Bumped on ABI/API-breaking changes to contract headers.
inline constexpr uint32_t ContractABI = 1;

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE

#endif
