//
// Copyright 2026 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//
#include "pxr/pxr.h"

#include "pxr/imaging/hdSt/dynamicTextureResolver.h"
#include "pxr/imaging/hdSt/dynamicUvTextureImplementation.h"
#include "pxr/imaging/hdSt/dynamicUvTextureObject.h"
#include "pxr/imaging/hdSt/materialNetwork.h"
#include "pxr/imaging/hdSt/renderDelegate.h"
#include "pxr/imaging/hdSt/resourceRegistry.h"
#include "pxr/imaging/hdSt/subtextureIdentifier.h"
#include "pxr/imaging/hdSt/textureIdentifier.h"
#include "pxr/imaging/hdSt/textureObject.h"
#include "pxr/imaging/hdSt/textureObjectRegistry.h"
#include "pxr/imaging/hdSt/unitTestGLDrawing.h"
#include "pxr/imaging/hdSt/unitTestHelper.h"

#include "pxr/imaging/hd/changeTracker.h"
#include "pxr/imaging/hd/driver.h"
#include "pxr/imaging/hd/material.h"
#include "pxr/imaging/hd/renderIndex.h"
#include "pxr/imaging/hd/tokens.h"
#include "pxr/imaging/hgi/hgi.h"
#include "pxr/imaging/hgi/tokens.h"

#include "pxr/base/tf/errorMark.h"
#include "pxr/base/vt/value.h"
#include "pxr/usd/sdf/path.h"

#include <iostream>
#include <memory>
#include <set>
#include <string>

PXR_NAMESPACE_USING_DIRECTIVE

namespace
{

void
_Check(bool condition, const char * const message)
{
    if (!condition) {
        std::cout << "FAILED: " << message << std::endl;
        exit(EXIT_FAILURE);
    }
}

class TestDynamicUvTextureImplementation final
    : public HdStDynamicUvTextureImplementation
{
public:
    bool pollResult = false;
    int loadCount = 0;
    int commitCount = 0;
    int pollCount = 0;
    int destroyCount = 0;
    int *prepareCount = nullptr;
    int prepareCountAtPoll = -1;

    HdStResourceRegistry *registryAtLoad = nullptr;
    Hgi *hgiAtLoad = nullptr;
    HdStResourceRegistry *registryAtCommit = nullptr;
    Hgi *hgiAtCommit = nullptr;
    HdStResourceRegistry *registryAtDestroy = nullptr;
    Hgi *hgiAtDestroy = nullptr;

    void Load(HdStDynamicUvTextureObject *texture) override
    {
        ++loadCount;
        registryAtLoad = texture->GetResourceRegistry();
        hgiAtLoad = texture->GetHgi();
    }

    void Commit(HdStDynamicUvTextureObject *texture) override
    {
        ++commitCount;
        registryAtCommit = texture->GetResourceRegistry();
        hgiAtCommit = texture->GetHgi();
    }

    bool IsValid(const HdStDynamicUvTextureObject *) override
    {
        return true;
    }

    bool PollForUpdate(HdStDynamicUvTextureObject *) override
    {
        ++pollCount;
        if (prepareCount) {
            prepareCountAtPoll = *prepareCount;
        }
        return pollResult;
    }

    void OnTextureObjectDestroyed(
        HdStDynamicUvTextureObject *texture) override
    {
        ++destroyCount;
        registryAtDestroy = texture->GetResourceRegistry();
        hgiAtDestroy = texture->GetHgi();
    }
};

class DefaultDynamicUvTextureImplementation final
    : public HdStDynamicUvTextureImplementation
{
public:
    int loadCount = 0;
    int commitCount = 0;

    void Load(HdStDynamicUvTextureObject *) override
    {
        ++loadCount;
    }

    void Commit(HdStDynamicUvTextureObject *) override
    {
        ++commitCount;
    }

    bool IsValid(const HdStDynamicUvTextureObject *) override
    {
        return true;
    }
};

class TestDynamicSubtextureIdentifier final
    : public HdStDynamicUvSubtextureIdentifier
{
public:
    TestDynamicSubtextureIdentifier(
        HdStDynamicUvTextureImplementation *implementation,
        size_t hashKey)
      : _implementation(implementation)
      , _hashKey(hashKey)
    {
    }

    std::unique_ptr<HdStSubtextureIdentifier> Clone() const override
    {
        return std::make_unique<TestDynamicSubtextureIdentifier>(
            _implementation, _hashKey);
    }

    HdStDynamicUvTextureImplementation *GetTextureImplementation() const
        override
    {
        return _implementation;
    }

protected:
    ID _Hash() const override
    {
        return _hashKey;
    }

private:
    HdStDynamicUvTextureImplementation *_implementation;
    size_t _hashKey;
};

class TestDynamicTextureResolver final : public HdStDynamicTextureResolver
{
public:
    int prepareCount = 0;
    int resolveCount = 0;
    std::string claimedPath;
    HdStDynamicUvTextureImplementation *implementation = nullptr;

    void PrepareFrame() override
    {
        ++prepareCount;
    }

    bool ResolveTextureIdentifier(
        const std::string &filePath,
        const VtValue &fallback,
        HdStTextureIdentifier *outIdentifier) override
    {
        ++resolveCount;
        if (filePath != claimedPath || !implementation) {
            return false;
        }

        *outIdentifier = HdStTextureIdentifier(
            TfToken(filePath),
            std::make_unique<TestDynamicSubtextureIdentifier>(
                implementation, /* hashKey = */ 1),
            fallback);
        return true;
    }
};

bool
_ProcessMaterialTexture(
    HdStResourceRegistry * const registry,
    const std::string &filePath,
    HdStMaterialNetwork * const materialNetwork)
{
    HdMaterialNetworkMap materialMap;
    HdMaterialNetwork &network =
        materialMap.map[HdMaterialTerminalTokens->surface];

    HdMaterialNode textureNode;
    textureNode.path = SdfPath("/TestMaterial/Texture");
    textureNode.identifier = TfToken("UsdUVTexture");
    textureNode.parameters[TfToken("file")] = VtValue(filePath);

    HdMaterialNode surfaceNode;
    surfaceNode.path = SdfPath("/TestMaterial/Surface");
    surfaceNode.identifier = TfToken("UsdPreviewSurface");

    HdMaterialRelationship relationship;
    relationship.inputId = textureNode.path;
    relationship.inputName = TfToken("rgb");
    relationship.outputId = surfaceNode.path;
    relationship.outputName = TfToken("diffuseColor");

    network.relationships.push_back(relationship);
    network.nodes.push_back(textureNode);
    network.nodes.push_back(surfaceNode);
    materialMap.terminals.push_back(surfaceNode.path);

    materialNetwork->ProcessMaterialNetwork(
        SdfPath("/TestMaterial"), materialMap, registry);
    return materialNetwork->GetTextureDescriptors().size() == 1;
}

void
_TestRegistryResolverHook(HdStResourceRegistry * const registry)
{
    // A render delegate installs its default procedural resolver; a direct
    // resource registry starts with no resolver (verified by
    // testHdStProcTextureResolver).
    _Check(registry->GetDynamicTextureResolver() != nullptr,
           "render delegate must install default resolver");

    auto resolver = std::make_shared<TestDynamicTextureResolver>();
    registry->SetDynamicTextureResolver(resolver);
    _Check(registry->GetDynamicTextureResolver() == resolver.get(),
           "resource registry resolver setter/getter");

    registry->SetDynamicTextureResolver(nullptr);
    _Check(registry->GetDynamicTextureResolver() == nullptr,
           "resource registry resolver can be cleared");
}

void
_TestMaterialNetworkDispatch(HdStResourceRegistry * const registry)
{
    TestDynamicUvTextureImplementation implementation;
    auto resolver = std::make_shared<TestDynamicTextureResolver>();
    resolver->claimedPath = "dynamic://materialtexture";
    resolver->implementation = &implementation;

    HdStMaterialNetwork materialNetwork;

    // With no resolver installed, stock static UV dispatch is unchanged.
    registry->SetDynamicTextureResolver(nullptr);
    _Check(_ProcessMaterialTexture(
               registry, "stockTexture.png", &materialNetwork),
           "stock texture descriptor was not produced");
    {
        HdStMaterialNetwork::TextureDescriptor const &desc =
            materialNetwork.GetTextureDescriptors().front();
        _Check(desc.type == HdStTextureType::Uv,
               "stock texture must be UV type");
        _Check(!desc.useTexturePrimToFindTexture,
               "stock texture must not use texture prim lookup");
        _Check(desc.textureId.GetFilePath() == TfToken("stockTexture.png"),
               "stock texture file path");
        _Check(dynamic_cast<const HdStDynamicUvSubtextureIdentifier *>(
                   desc.textureId.GetSubtextureIdentifier()) == nullptr,
               "stock texture must not have dynamic subtexture");
        _Check(dynamic_cast<const HdStAssetUvSubtextureIdentifier *>(
                   desc.textureId.GetSubtextureIdentifier()) != nullptr,
               "stock texture must have asset UV subtexture");
    }

    // With a resolver installed, a claimed path produces a dynamic texture.
    registry->SetDynamicTextureResolver(resolver);
    int resolveCountBefore = resolver->resolveCount;
    _Check(_ProcessMaterialTexture(
               registry, resolver->claimedPath, &materialNetwork),
           "resolved texture descriptor was not produced");
    _Check(resolver->resolveCount == resolveCountBefore + 1,
           "resolver must be called for texture file path");
    {
        HdStMaterialNetwork::TextureDescriptor const &desc =
            materialNetwork.GetTextureDescriptors().front();
        _Check(desc.type == HdStTextureType::Uv,
               "resolved dynamic texture must stay UV type");
        _Check(!desc.useTexturePrimToFindTexture,
               "resolved dynamic texture must not use texture prim lookup");
        _Check(desc.textureId.GetFilePath() ==
                   TfToken(resolver->claimedPath),
               "resolved dynamic texture file path");
        const auto *subId =
            dynamic_cast<const TestDynamicSubtextureIdentifier *>(
                desc.textureId.GetSubtextureIdentifier());
        _Check(subId != nullptr,
               "resolved dynamic texture must have test subtexture");
        _Check(subId->GetTextureImplementation() == &implementation,
               "resolved dynamic texture implementation");
    }

    // A declined path falls through to stock static UV dispatch.
    resolveCountBefore = resolver->resolveCount;
    _Check(_ProcessMaterialTexture(
               registry, "declinedTexture.png", &materialNetwork),
           "declined texture descriptor was not produced");
    _Check(resolver->resolveCount == resolveCountBefore + 1,
           "resolver must be consulted for declined path");
    {
        HdStMaterialNetwork::TextureDescriptor const &desc =
            materialNetwork.GetTextureDescriptors().front();
        _Check(desc.type == HdStTextureType::Uv,
               "declined texture must be UV type");
        _Check(desc.textureId.GetFilePath() ==
                   TfToken("declinedTexture.png"),
               "declined texture file path");
        _Check(dynamic_cast<const HdStAssetUvSubtextureIdentifier *>(
                   desc.textureId.GetSubtextureIdentifier()) != nullptr,
               "declined texture must have stock asset UV subtexture");
    }

    // A declined UDIM path falls through to stock UDIM dispatch.
    _Check(_ProcessMaterialTexture(
               registry, "uv.<UDIM>.png", &materialNetwork),
           "declined UDIM descriptor was not produced");
    {
        HdStMaterialNetwork::TextureDescriptor const &desc =
            materialNetwork.GetTextureDescriptors().front();
        _Check(desc.type == HdStTextureType::Udim,
               "declined UDIM texture must be Udim type");
        _Check(desc.textureId.GetFilePath() == TfToken("uv.<UDIM>.png"),
               "declined UDIM texture file path");
        _Check(dynamic_cast<const HdStUdimSubtextureIdentifier *>(
                   desc.textureId.GetSubtextureIdentifier()) != nullptr,
               "declined UDIM texture must have stock Udim subtexture");
    }

    registry->SetDynamicTextureResolver(nullptr);
}

void
_TestDynamicTextureLifecycle(
    HdStResourceRegistry * const registry,
    Hgi * const hgi)
{
    DefaultDynamicUvTextureImplementation defaultImpl;
    _Check(!defaultImpl.PollForUpdate(nullptr),
           "default PollForUpdate must return false");
    defaultImpl.OnTextureObjectDestroyed(nullptr);

    HdSt_TextureObjectRegistry textureRegistry(registry);
    TestDynamicUvTextureImplementation implementation;

    HdStTextureObjectSharedPtr object = textureRegistry.AllocateTextureObject(
        HdStTextureIdentifier(
            TfToken("dynamic://lifecycle"),
            std::make_unique<TestDynamicSubtextureIdentifier>(
                &implementation, /* hashKey = */ 2)),
        HdStTextureType::Uv);
    _Check(object != nullptr, "dynamic texture object allocation");
    auto * const dynamicObject =
        dynamic_cast<HdStDynamicUvTextureObject *>(object.get());
    _Check(dynamicObject != nullptr,
           "dynamic subtexture must allocate dynamic UV texture object");
    _Check(dynamicObject->GetResourceRegistry() == registry,
           "dynamic texture object resource registry accessor");
    _Check(dynamicObject->GetHgi() == hgi,
           "dynamic texture object Hgi accessor");

    // First commit from the pending allocation.
    std::set<HdStTextureObjectSharedPtr> committed = textureRegistry.Commit();
    _Check(committed.count(object) == 1,
           "new dynamic texture must be committed");
    _Check(implementation.loadCount == 1 &&
               implementation.commitCount == 1,
           "new dynamic texture must be loaded and committed");
    _Check(implementation.registryAtLoad == registry &&
               implementation.hgiAtLoad == hgi,
           "dynamic texture accessors during Load");
    _Check(implementation.registryAtCommit == registry &&
               implementation.hgiAtCommit == hgi,
           "dynamic texture accessors during Commit");

    // Poll returning false must not make the texture dirty.
    implementation.pollResult = false;
    int pollCountBefore = implementation.pollCount;
    committed = textureRegistry.Commit();
    _Check(implementation.pollCount == pollCountBefore + 1,
           "PollForUpdate must be queried during commit");
    _Check(committed.empty(),
           "PollForUpdate false must not recommit texture");
    _Check(implementation.loadCount == 1 &&
               implementation.commitCount == 1,
           "PollForUpdate false must not reload texture");

    // Poll returning true drives Load/Commit for this cycle only.
    implementation.pollResult = true;
    pollCountBefore = implementation.pollCount;
    committed = textureRegistry.Commit();
    _Check(implementation.pollCount == pollCountBefore + 1,
           "PollForUpdate true must be queried during commit");
    _Check(committed.count(object) == 1,
           "PollForUpdate true must recommit texture");
    _Check(implementation.loadCount == 2 &&
               implementation.commitCount == 2,
           "PollForUpdate true must reload and commit texture");

    // Returning false again must stop updates (no always-dirty behavior).
    implementation.pollResult = false;
    committed = textureRegistry.Commit();
    _Check(committed.empty(),
           "PollForUpdate false after update must not recommit");
    _Check(implementation.loadCount == 2 &&
               implementation.commitCount == 2,
           "PollForUpdate false after update must not reload");

    // Destroying the texture object invokes the destruction hook.
    object.reset();
    _Check(implementation.destroyCount == 0,
           "OnTextureObjectDestroyed must not be called early");
    textureRegistry.GarbageCollect();
    _Check(implementation.destroyCount == 1,
           "OnTextureObjectDestroyed must be called once on destruction");
    _Check(implementation.registryAtDestroy == registry &&
               implementation.hgiAtDestroy == hgi,
           "dynamic texture accessors during OnTextureObjectDestroyed");
}

void
_TestCommitResourcesPrepareFrame()
{
    std::unique_ptr<Hgi> hgi = Hgi::CreatePlatformDefaultHgi();
    _Check(bool(hgi), "failed to create Hgi for CommitResources test");

    HdDriver hgiDriver{
        HgiTokens->renderDriver,
        VtValue(hgi.get())};
    HdStRenderDelegate renderDelegate;
    std::unique_ptr<HdRenderIndex> renderIndex(
        HdRenderIndex::New(&renderDelegate, {&hgiDriver}));
    _Check(bool(renderIndex),
           "failed to create render index for CommitResources test");

    auto registry = std::static_pointer_cast<HdStResourceRegistry>(
        renderIndex->GetResourceRegistry());
    _Check(bool(registry),
           "failed to get resource registry for CommitResources test");

    TestDynamicUvTextureImplementation implementation;
    auto resolver = std::make_shared<TestDynamicTextureResolver>();
    resolver->claimedPath = "dynamic://commitresources";
    resolver->implementation = &implementation;
    implementation.pollResult = true;
    implementation.prepareCount = &resolver->prepareCount;

    registry->SetDynamicTextureResolver(resolver);
    HdStTextureObjectSharedPtr object = registry->AllocateTextureObject(
        HdStTextureIdentifier(
            TfToken("dynamic://commitresources"),
            std::make_unique<TestDynamicSubtextureIdentifier>(
                &implementation, /* hashKey = */ 3)),
        HdStTextureType::Uv);
    _Check(object != nullptr,
           "dynamic texture allocation before CommitResources");
    _Check(resolver->prepareCount == 0,
           "PrepareFrame must not be called before CommitResources");

    renderDelegate.CommitResources(&renderIndex->GetChangeTracker());
    _Check(resolver->prepareCount == 1,
           "CommitResources must call PrepareFrame once");
    _Check(implementation.prepareCountAtPoll == 1,
           "PrepareFrame must run before dynamic texture polling");
    _Check(implementation.loadCount == 1 &&
               implementation.commitCount == 1,
           "dynamic texture must commit during CommitResources");

    renderDelegate.CommitResources(&renderIndex->GetChangeTracker());
    _Check(resolver->prepareCount == 2,
           "each CommitResources must call PrepareFrame");
    _Check(implementation.prepareCountAtPoll == 2,
           "PrepareFrame must run before each poll cycle");
    _Check(implementation.loadCount == 2 &&
               implementation.commitCount == 2,
           "dynamic texture must recommit during CommitResources");
}

class My_TestGLDrawing final : public HdSt_UnitTestGLDrawing
{
public:
    void InitTest() override
    {
        _driver = std::make_unique<HdSt_TextureTestDriver>();
    }

    void DrawTest() override
    {
        std::cout << "DrawTest not supported" << std::endl;
        exit(EXIT_FAILURE);
    }

    void OffscreenTest() override
    {
        HdStResourceRegistrySharedPtr const &registry =
            _driver->GetResourceRegistry();
        _Check(bool(registry), "texture test resource registry");

        _TestRegistryResolverHook(registry.get());
        _TestMaterialNetworkDispatch(registry.get());
        _TestDynamicTextureLifecycle(registry.get(), _driver->GetHgi());
        _TestCommitResourcesPrepareFrame();
    }

private:
    std::unique_ptr<HdSt_TextureTestDriver> _driver;
};

} // namespace

int
main(int argc, char *argv[])
{
    TfErrorMark errorMark;

    My_TestGLDrawing driver;
    driver.RunTest(argc, argv);

    if (errorMark.IsClean()) {
        std::cout << "OK" << std::endl;
        return EXIT_SUCCESS;
    }

    std::cout << "FAILED" << std::endl;
    return EXIT_FAILURE;
}
