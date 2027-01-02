//
// Copyright 2026
//
#include "usdDynamicTextures/Api.h"
#include "usdDynamicTextures/DynamicTextureContract.h"

#ifndef DYNTEX_PLUGIN_VERSION
#define DYNTEX_PLUGIN_VERSION "dev"
#endif

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

const char*
GetPluginVersion()
{
    return DYNTEX_PLUGIN_VERSION;
}

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE
