//
// Copyright 2026
//
#ifndef USD_DYNAMIC_TEXTURES_API_H
#define USD_DYNAMIC_TEXTURES_API_H

#include "pxr/pxr.h"

#if defined(_WIN32)
#define USD_DYNAMIC_TEXTURES_EXPORT __declspec(dllexport)
#else
#define USD_DYNAMIC_TEXTURES_EXPORT __attribute__((visibility("default")))
#endif

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

/// Exported identity of the dynamic texture contract plugin.
USD_DYNAMIC_TEXTURES_EXPORT const char* GetPluginVersion();

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE

#endif
