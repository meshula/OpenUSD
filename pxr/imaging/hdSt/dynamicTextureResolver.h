//
// Copyright 2026
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//
#ifndef PXR_IMAGING_HD_ST_DYNAMIC_TEXTURE_RESOLVER_H
#define PXR_IMAGING_HD_ST_DYNAMIC_TEXTURE_RESOLVER_H

#include "pxr/pxr.h"
#include "pxr/imaging/hdSt/api.h"
#include "pxr/base/vt/value.h"

#include <string>

PXR_NAMESPACE_OPEN_SCOPE

class HdStTextureIdentifier;

/// \class HdStDynamicTextureResolver
///
/// Optional, session-scoped extension point that lets a host or plugin
/// resolve material texture file references to dynamically supplied texture
/// sources (for example procedural generators, image sequences, or streaming
/// media) without modifying hdSt's material dispatch or introducing new USD
/// schemas or value-resolution behavior.
///
/// A resolver is installed on a specific HdStResourceRegistry via
/// SetDynamicTextureResolver; it is not process-global state. A direct
/// HdStResourceRegistry starts without a resolver; HdStRenderDelegate
/// installs the built-in procedural resolver (for proc-smpte:// paths) by
/// default, which hosts may replace or clear. When no resolver is installed,
/// or when ResolveTextureIdentifier returns false for a path, hdSt follows
/// its stock static texture dispatch (asset UV, UDIM, Ptex, or explicit
/// HdStTextureIdentifier material values) exactly as before.
///
/// Lifecycle and threading:
/// - The resolver is owned by the resource registry's shared_ptr and is used
///   for the lifetime of that session. SetDynamicTextureResolver must be
///   called before rendering/commits begin.
/// - ResolveTextureIdentifier is called on the render thread during material
///   network processing (HdStMaterialSync) for a texture node's resolved
///   string/SdfAssetPath file input. It must be cheap and non-blocking: it
///   should resolve/claim the source and construct an HdStTextureIdentifier,
///   not perform decode, I/O waits, or GPU work.
/// - PrepareFrame is called on the render thread once at the start of
///   HdStRenderDelegate::CommitResources, before HdStResourceRegistry::Commit
///   processes dirty/polled textures. It is intended for non-blocking
///   scheduler work (for example prefetch/preroll or updating per-frame
///   timing state) and must not block the render thread.
///
/// When claiming a path, the returned HdStTextureIdentifier must carry an
/// HdStDynamicUvSubtextureIdentifier whose GetTextureImplementation() returns
/// an HdStDynamicUvTextureImplementation for the source's Load/Commit/
/// IsValid lifecycle. The texture identifier should remain stable for a given
/// source use so hdSt's texture cache and material batching remain stable;
/// content updates are signaled through PollForUpdate on the implementation
/// rather than by changing the identifier per frame.
class HdStDynamicTextureResolver
{
public:
    virtual ~HdStDynamicTextureResolver() = default;

    /// Called once per commit before texture commit processing. Allows a
    /// session resolver to perform non-blocking frame preparation (e.g.
    /// updating current target time or issuing prefetch/preroll requests).
    /// Default implementation is a no-op.
    virtual void PrepareFrame() {}

    /// Called for a material texture node's file value when it resolves to a
    /// std::string or SdfAssetPath.
    ///
    /// \param filePath Resolved asset/file path string from the material node.
    /// \param fallback Fallback value authored/computed for the texture node
    ///        (same value hdSt uses for stock texture identifiers).
    /// \param outIdentifier On return true, receives the HdStTextureIdentifier
    ///        to use for this texture. Must be a valid identifier; leaving it
    ///        unchanged or returning false indicates the resolver declines.
    /// \return true if this resolver claims the source and outIdentifier was
    ///         filled; false to let hdSt perform its stock static texture
    ///         dispatch unchanged.
    ///
    /// This method is called during material synchronization on the render
    /// thread and must not block on I/O, decoding, or GPU waits. It is valid
    /// to return false for unclaimed paths.
    virtual bool ResolveTextureIdentifier(
        const std::string &filePath,
        const VtValue &fallback,
        HdStTextureIdentifier *outIdentifier) = 0;
};

PXR_NAMESPACE_CLOSE_SCOPE

#endif // PXR_IMAGING_HD_ST_DYNAMIC_TEXTURE_RESOLVER_H
