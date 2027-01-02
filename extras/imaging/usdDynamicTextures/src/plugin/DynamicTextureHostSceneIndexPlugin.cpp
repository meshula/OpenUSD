//
// Copyright 2026
//
#include "DynamicTextureHostSceneIndexPlugin.h"
#include "DynamicTextureHost.h"

#include "pxr/imaging/hd/filteringSceneIndex.h"
#include "pxr/imaging/hd/sceneGlobalsSchema.h"
#include "pxr/imaging/hd/sceneIndexPluginRegistry.h"

#include "pxr/base/tf/type.h"

PXR_NAMESPACE_OPEN_SCOPE

TF_DEFINE_PRIVATE_TOKENS(
    _tokens,
    ((sceneIndexPluginName, "HdDynamicTextureHostSceneIndexPlugin"))
);

TF_REGISTRY_FUNCTION(TfType)
{
    HdSceneIndexPluginRegistry::Define<HdDynamicTextureHostSceneIndexPlugin>();
}

TF_REGISTRY_FUNCTION(HdSceneIndexPlugin)
{
    static const HdSceneIndexPluginRegistry::InsertionPhase insertionPhase = 0;
    HdSceneIndexPluginRegistry::GetInstance().RegisterSceneIndexForRenderer(
        "GL",
        _tokens->sceneIndexPluginName,
        nullptr,
        insertionPhase,
        HdSceneIndexPluginRegistry::InsertionOrderAtEnd);
}

namespace {

class _HostTimeSceneIndex final : public HdSingleInputFilteringSceneIndexBase
{
public:
    static TfRefPtr<_HostTimeSceneIndex> New(
        const HdSceneIndexBaseRefPtr &inputSceneIndex)
    {
        return TfCreateRefPtr(new _HostTimeSceneIndex(inputSceneIndex));
    }

    HdSceneIndexPrim GetPrim(const SdfPath &primPath) const override
    {
        return _GetInputSceneIndex()->GetPrim(primPath);
    }

    SdfPathVector GetChildPrimPaths(const SdfPath &primPath) const override
    {
        return _GetInputSceneIndex()->GetChildPrimPaths(primPath);
    }

protected:
    explicit _HostTimeSceneIndex(const HdSceneIndexBaseRefPtr &inputSceneIndex)
        : HdSingleInputFilteringSceneIndexBase(inputSceneIndex)
    {
        _UpdateTime();
    }

    void _PrimsAdded(
        const HdSceneIndexBase &,
        const HdSceneIndexObserver::AddedPrimEntries &entries) override
    {
        _SendPrimsAdded(entries);
    }

    void _PrimsRemoved(
        const HdSceneIndexBase &,
        const HdSceneIndexObserver::RemovedPrimEntries &entries) override
    {
        _SendPrimsRemoved(entries);
    }

    void _PrimsDirtied(
        const HdSceneIndexBase &,
        const HdSceneIndexObserver::DirtiedPrimEntries &entries) override
    {
        const HdDataSourceLocator &frameLocator =
            HdSceneGlobalsSchema::GetCurrentFrameLocator();
        const HdDataSourceLocator &tcpsLocator =
            HdSceneGlobalsSchema::GetTimeCodesPerSecondLocator();
        bool timeDirty = false;
        for (const HdSceneIndexObserver::DirtiedPrimEntry &entry : entries) {
            if (!entry.primPath.IsAbsoluteRootPath()) {
                continue;
            }
            if (entry.dirtyLocators.Intersects(frameLocator) ||
                entry.dirtyLocators.Intersects(tcpsLocator)) {
                timeDirty = true;
                break;
            }
        }
        if (timeDirty) {
            _UpdateTime();
        }
        _SendPrimsDirtied(entries);
    }

private:
    void _UpdateTime()
    {
        const HdSceneGlobalsSchema globals =
            HdSceneGlobalsSchema::GetFromSceneIndex(_GetInputSceneIndex());
        if (!globals) {
            return;
        }
        const HdDoubleDataSourceHandle frameDs = globals.GetCurrentFrame();
        if (!frameDs) {
            return;
        }
        double tcps = 24.0;
        if (const HdDoubleDataSourceHandle tcpsDs =
                globals.GetTimeCodesPerSecond()) {
            tcps = tcpsDs->GetTypedValue(0.0);
        }
        UsdDynamicTextures::HdDynamicTextureHostUpdateStageTime(
            frameDs->GetTypedValue(0.0), tcps);
    }
};

} // namespace

HdDynamicTextureHostSceneIndexPlugin::HdDynamicTextureHostSceneIndexPlugin()
    = default;

HdSceneIndexBaseRefPtr
HdDynamicTextureHostSceneIndexPlugin::_AppendSceneIndex(
    const HdSceneIndexBaseRefPtr &inputScene,
    const HdContainerDataSourceHandle &)
{
    return _HostTimeSceneIndex::New(inputScene);
}

PXR_NAMESPACE_CLOSE_SCOPE
