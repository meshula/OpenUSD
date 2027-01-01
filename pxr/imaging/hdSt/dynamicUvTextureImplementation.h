//
// Copyright 2020 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//
#ifndef PXR_IMAGING_HD_ST_DYNAMIC_UV_TEXTURE_IMPLEMENTATION_H
#define PXR_IMAGING_HD_ST_DYNAMIC_UV_TEXTURE_IMPLEMENTATION_H

#include "pxr/pxr.h"

PXR_NAMESPACE_OPEN_SCOPE

class HdStDynamicUvTextureObject;

/// \class HdStDynamicUvTextureImplementation
///
/// Allows external clients to specify how a UV texture is loaded from, e.g.,
/// a file and how it is committed to the GPU. Optional lifecycle hooks
/// (PollForUpdate/OnTextureObjectDestroyed) are additive defaults that keep
/// existing implementations source-compatible and preserve stock behavior.
///
class HdStDynamicUvTextureImplementation
{
public:
    virtual ~HdStDynamicUvTextureImplementation() = default;

    /// Called during the load phase of the Storm texture system
    /// when a texture file is supposed to be loaded to the CPU.
    ///
    /// This method has to be thread-safe.
    ///
    virtual void Load(HdStDynamicUvTextureObject *textureObject) = 0;

    /// Called during the commit phase of the Storm texture system
    /// when the CPU texture is committed to the GPU.
    virtual void Commit(HdStDynamicUvTextureObject *textureObject) = 0;

    /// Queried by, e.g., the material system to determine whether
    /// to use, e.g., the fallback value of a texture node.
    virtual bool IsValid(const HdStDynamicUvTextureObject *textureObject) = 0;

    /// Non-blocking, main/render-thread poll called before the texture commit
    /// pass for dynamic UV texture objects (HdSt_TextureObjectRegistry::Commit,
    /// before Load/Commit). Implementations return true iff this texture needs
    /// Load()/Commit() this cycle, e.g. a new content generation has become
    /// ready or a visible fallback/readiness transition must take effect.
    ///
    /// This is deliberately not an unconditional always-dirty mechanism:
    /// return false when the displayed content is unchanged or still pending
    /// (the texture remains as committed), avoiding per-frame load/upload
    /// churn. PollForUpdate must not block on I/O, decode, or GPU waits.
    /// The default returns false, preserving stock dynamic texture behavior
    /// for implementations that do not opt in.
    virtual bool PollForUpdate(HdStDynamicUvTextureObject *) { return false; }

    /// Called from HdStDynamicUvTextureObject's destructor so implementations
    /// can release staged/held leases, backend references, or other resources
    /// associated with the texture object. Must be safe to call during texture
    /// registry cleanup and should not assume Load()/Commit() will be called
    /// afterwards. The default implementation is a no-op.
    virtual void OnTextureObjectDestroyed(HdStDynamicUvTextureObject *) {}
};

PXR_NAMESPACE_CLOSE_SCOPE

#endif
