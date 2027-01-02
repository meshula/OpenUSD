//
// Copyright 2026
//
// hdSt wiring smoke: contract resolver + dynamic texture identifier +
// HdStDynamicUvTextureImplementation through HdSt_TextureHandleRegistry
// commit hook (CPU upload path; no rendering required).
#include "usdDynamicTextures/HdStSession.h"
#include "usdDynamicTextures/SyntheticProviders.h"

#include "pxr/imaging/hdSt/dynamicUvTextureImplementation.h"
#include "pxr/imaging/hdSt/dynamicUvTextureObject.h"
#include "pxr/imaging/hdSt/materialNetwork.h"
#include "pxr/imaging/hdSt/resourceRegistry.h"
#include "pxr/imaging/hdSt/subtextureIdentifier.h"
#include "pxr/imaging/hdSt/textureHandle.h"
#include "pxr/imaging/hdSt/textureHandleRegistry.h"
#include "pxr/imaging/hdSt/textureIdentifier.h"
#include "pxr/imaging/hdSt/textureObject.h"
#include "pxr/imaging/hgi/hgi.h"

#include "pxr/imaging/hd/material.h"
#include "pxr/imaging/hd/tokens.h"
#include "pxr/base/tf/errorMark.h"
#include "pxr/base/vt/value.h"
#include "pxr/usd/sdf/path.h"

#include <cmath>
#include <cstdio>
#include <memory>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace UsdDynamicTextures;

namespace {

int g_failures = 0;
int g_checks = 0;

void Expect(bool condition, const char *message)
{
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::fprintf(stderr, "FAIL: %s\n", message);
    }
}

} // namespace

int main()
{
    TfErrorMark errorMark;
    std::unique_ptr<Hgi> hgi = Hgi::CreatePlatformDefaultHgi();
    if (!hgi) {
        std::fprintf(stderr, "hdst wiring smoke: no Hgi backend available\n");
        return 1;
    }

    auto session = CreateHdDynamicTextureSession();
    RegisterSyntheticProviders(session->GetRegistry());

    HdStTextureIdentifier validId;
    bool claimed = false;
    {
        HdStResourceRegistry resourceRegistry(hgi.get());
        resourceRegistry.SetDynamicTextureResolver(session->GetResolver());
        Expect(resourceRegistry.GetDynamicTextureResolver() ==
               session->GetResolver().get(),
               "resource registry resolver setter/getter");
        {
            HdSt_TextureHandleRegistry handles(&resourceRegistry);
            VtValue fallback;

            // Unknown path is declined (stock static texture path).
            HdStTextureIdentifier unknownId;
            Expect(!session->GetResolver()->ResolveTextureIdentifier(
                       "unknown://source", fallback, &unknownId),
                   "resolver declines unknown source");

            // Synthetic timecode source path is claimed.
            claimed = session->GetResolver()->ResolveTextureIdentifier(
                "proc-timecode://clock?fps=24&scale=1&padding=1&width=88&height=8",
                fallback, &validId);
            Expect(claimed, "resolver claims proc-timecode source");
            const auto *subId = claimed
                ? dynamic_cast<const HdStDynamicUvSubtextureIdentifier *>(
                      validId.GetSubtextureIdentifier())
                : nullptr;
            Expect(subId != nullptr &&
                   subId->GetTextureImplementation() != nullptr,
                   "resolved id carries dynamic subtexture implementation");

            FrameContext ctx;
            ctx.defaultTargetTime = 0.0;
            ctx.nowSeconds = 0.0;
            session->SetFrameContext(ctx);
            session->GetResolver()->PrepareFrame();

            HdStTextureHandleSharedPtr handle =
                handles.AllocateTextureHandle(
                    validId,
                    HdStTextureType::Uv,
                    HdSamplerParameters(
                        HdWrapClamp, HdWrapClamp, HdWrapClamp,
                        HdMinFilterNearest, HdMagFilterNearest),
                    /*memoryRequest=*/0,
                    /*shaderCode=*/HdStShaderCodePtr());
            Expect(bool(handle), "allocate dynamic texture handle");
            Expect(bool(handle) &&
                   dynamic_cast<HdStDynamicUvTextureObject *>(
                       handle->GetTextureObject().get()) != nullptr,
                   "texture object is dynamic UV object");

            // Commit cycle 1: resolver PrepareFrame + PollForUpdate hook
            // stages generation 1; Load uploads CPU pixels; Commit creates
            // Hgi texture.
            session->GetResolver()->PrepareFrame();
            handles.Commit();
            auto obj = handle
                ? std::dynamic_pointer_cast<HdStDynamicUvTextureObject>(
                      handle->GetTextureObject())
                : nullptr;
            Expect(bool(obj), "dynamic texture object retained");
            Expect(bool(obj) && bool(obj->GetTexture()),
                   "texture created on commit");
            Expect(bool(obj) && obj->IsValid(), "dynamic texture valid");
            Expect(obj && obj->GetTexture() &&
                   obj->GetTexture()->GetDescriptor().dimensions ==
                       GfVec3i(88, 8, 1),
                   "timecode texture dimensions");
            SchedulerStats stats = session->GetScheduler().GetStats();
            Expect(stats.bindNewLeaseCount == 1, "first generation bound");
            Expect(stats.leasesOutstanding == 1,
                   "one committed lease outstanding after first commit");

            // Same target/generation: no poll update, no new bind.
            session->GetResolver()->PrepareFrame();
            handles.Commit();
            stats = session->GetScheduler().GetStats();
            Expect(stats.bindNewLeaseCount == 1,
                   "unchanged target/generation not rebound");
            Expect(stats.leasesOutstanding == 1,
                   "no extra lease on no-change commit");

            // Advance one frame: new generation -> PollForUpdate true ->
            // recommit, old lease retired after prototype upload completion.
            ctx.defaultTargetTime = 1.0 / 24.0;
            session->SetFrameContext(ctx);
            session->GetResolver()->PrepareFrame();
            handles.Commit();
            stats = session->GetScheduler().GetStats();
            Expect(stats.bindNewLeaseCount == 2,
                   "new frame generation bound on advance");
            Expect(stats.leasesOutstanding == 1,
                   "old lease retired after new commit");
            Expect(bool(obj) && bool(obj->GetTexture()) && obj->IsValid(),
                   "texture still valid after update");

            // Clear handle/object so destructor OnTextureObjectDestroyed hook
            // unregisters consumer and releases committed lease.
            obj.reset();
            handle.reset();
        }
        // Handles registry destroyed; texture object destructor ran.
        Expect(session->GetScheduler().GetStats().leasesOutstanding == 0,
               "all leases released after texture object destruction");
    }

    // Material-network provider resolution hook (H2): a UsdUVTexture node
    // pointing at a resolver-claimed source produces a texture descriptor
    // carrying our dynamic subtexture identifier.
    {
        auto matSession = CreateHdDynamicTextureSession();
        RegisterSyntheticProviders(matSession->GetRegistry());
        HdStResourceRegistry matRegistry(hgi.get());
        matRegistry.SetDynamicTextureResolver(matSession->GetResolver());

        HdMaterialNetworkMap matMap;
        HdMaterialNetwork &network =
            matMap.map[HdMaterialTerminalTokens->surface];
        HdMaterialNode texNode;
        texNode.path = SdfPath("/Mat/Tex");
        texNode.identifier = TfToken("UsdUVTexture");
        const std::string matSourcePath =
            "proc-timecode://matclock?fps=24&scale=1&padding=1&width=88&height=8";
        texNode.parameters[TfToken("file")] = VtValue(matSourcePath);
        HdMaterialNode surfNode;
        surfNode.path = SdfPath("/Mat/Surface");
        surfNode.identifier = TfToken("UsdPreviewSurface");
        HdMaterialRelationship rel;
        rel.inputId = texNode.path;
        rel.inputName = TfToken("rgb");
        rel.outputId = surfNode.path;
        rel.outputName = TfToken("diffuseColor");
        network.relationships.push_back(rel);
        network.nodes.push_back(texNode);
        network.nodes.push_back(surfNode); // terminal last
        matMap.terminals.push_back(surfNode.path);

        HdStMaterialNetwork processor;
        processor.ProcessMaterialNetwork(
            SdfPath("/Mat"), matMap, &matRegistry);
        const auto &descs = processor.GetTextureDescriptors();
        Expect(!descs.empty(), "material network produces texture descriptor");
        bool resolvedDynamic = false;
        for (const auto &desc : descs) {
            if (desc.textureId.GetFilePath() == TfToken(matSourcePath)) {
                const auto *dynSub = dynamic_cast<
                    const HdStDynamicUvSubtextureIdentifier *>(
                        desc.textureId.GetSubtextureIdentifier());
                if (dynSub && dynSub->GetTextureImplementation()) {
                    resolvedDynamic = true;
                    Expect(desc.type == HdStTextureType::Uv,
                           "material network dynamic texture stays UV type");
                }
            }
        }
        Expect(resolvedDynamic,
               "material network resolver hook injects dynamic identifier");
    }

    // Error mark should be clean (no TF_VERIFY errors from normal lifecycle).
    Expect(errorMark.IsClean(), "no Tf errors during wiring lifecycle");

    if (g_failures != 0) {
        std::fprintf(stderr, "hdst wiring smoke: %d/%d checks FAILED\n",
                     g_failures, g_checks);
        return 1;
    }
    std::printf("hdst wiring smoke: OK (%d checks)\n", g_checks);
    return 0;
}
