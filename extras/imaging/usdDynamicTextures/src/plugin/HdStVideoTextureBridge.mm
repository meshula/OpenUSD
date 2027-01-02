//
// Copyright 2026
//
// Apple Metal bridge for zero-copy CVPixelBuffer/IOSurface video leases:
// wraps Y/CbCr IOSurface planes with HgiMetal::CreateTextureFromIOSurface and
// converts them to an RGBA Hgi texture with a GLSLFX compute shader.
#include "HdStVideoTextureBridge.h"

#include "usdDynamicTextures/FileVideoProvider.h"

#include "pxr/imaging/hdSt/dynamicUvTextureObject.h"
#include "pxr/imaging/hdSt/glslProgram.h"
#include "pxr/imaging/hdSt/resourceRegistry.h"
#include "pxr/imaging/hgi/computeCmds.h"
#include "pxr/imaging/hgi/computePipeline.h"
#include "pxr/imaging/hgi/resourceBindings.h"
#include "pxr/imaging/hgi/sampler.h"
#include "pxr/imaging/hgi/shaderFunctionDesc.h"
#include "pxr/imaging/hgi/shaderProgram.h"
#include "pxr/imaging/hgi/texture.h"
#include "pxr/imaging/hgi/tokens.h"
#include "pxr/imaging/hgiMetal/hgi.h"

#include "pxr/base/plug/plugin.h"
#include "pxr/base/plug/registry.h"
#include "pxr/base/tf/stringUtils.h"
#include "pxr/base/tf/token.h"

#include <CoreVideo/CoreVideo.h>

#include <mutex>
#include <string>

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

namespace {

TfToken GetPluginVideoShaderPath()
{
    static TfToken path;
    static std::once_flag once;
    std::call_once(once, []() {
        std::string shaderPath;
        PlugPluginPtr plugin =
            PlugRegistry::GetInstance().GetPluginWithName(
                DYNTEX_PLUGIN_NAME);
        if (plugin) {
            shaderPath = PlugFindPluginResource(
                plugin, "videoTexture.glslfx");
        }
        if (shaderPath.empty()) {
            shaderPath = DYNTEX_VIDEO_SHADER_SOURCE_PATH;
        }
        path = TfToken(shaderPath);
    });
    return path;
}

bool CommitGpuYCbCrLease(
    HdStDynamicUvTextureObject *textureObject,
    const PlanePayload &plane)
{
    if (!textureObject || !plane.IsGpu()) {
        return false;
    }
    Hgi * const hgi = textureObject->GetHgi();
    if (!hgi) {
        return false;
    }
    const GpuTexturePayload *gpu =
        std::get_if<GpuTexturePayload>(&plane.data);
    if (!gpu || gpu->backend != GpuBackend::Metal ||
        gpu->handleType != TfToken("CVPixelBuffer") ||
        gpu->handles.empty()) {
        return false;
    }
    HgiMetal * const hgiMetal = dynamic_cast<HgiMetal *>(hgi);
    if (!hgiMetal) {
        return false;
    }
    CVPixelBufferRef pixelBuffer = FileVideoGetPixelBuffer(plane);
    if (!pixelBuffer) {
        return false;
    }
    IOSurfaceRef surface = CVPixelBufferGetIOSurface(pixelBuffer);
    if (!surface || CVPixelBufferGetPlaneCount(pixelBuffer) < 2) {
        return false;
    }
    const size_t yWidth = CVPixelBufferGetWidthOfPlane(pixelBuffer, 0);
    const size_t yHeight = CVPixelBufferGetHeightOfPlane(pixelBuffer, 0);
    const size_t cbcrWidth =
        CVPixelBufferGetWidthOfPlane(pixelBuffer, 1);
    const size_t cbcrHeight =
        CVPixelBufferGetHeightOfPlane(pixelBuffer, 1);
    if (yWidth == 0 || yHeight == 0 || cbcrWidth == 0 || cbcrHeight == 0) {
        return false;
    }
    const bool inputIs420 = cbcrHeight < yHeight;

    HgiTextureDesc yDesc;
    yDesc.debugName = "HdDynamicVideoY";
    yDesc.usage = HgiTextureUsageBitsShaderRead;
    yDesc.format = HgiFormatUNorm8;
    yDesc.type = HgiTextureType2D;
    yDesc.dimensions = GfVec3i(int(yWidth), int(yHeight), 1);
    yDesc.layerCount = 1;
    yDesc.mipLevels = 1;
    yDesc.sampleCount = HgiSampleCount1;

    HgiTextureDesc cbcrDesc;
    cbcrDesc.debugName = "HdDynamicVideoCbCr";
    cbcrDesc.usage = HgiTextureUsageBitsShaderRead;
    cbcrDesc.format = HgiFormatUNorm8Vec2;
    cbcrDesc.type = HgiTextureType2D;
    cbcrDesc.dimensions = GfVec3i(int(cbcrWidth), int(cbcrHeight), 1);
    cbcrDesc.layerCount = 1;
    cbcrDesc.mipLevels = 1;
    cbcrDesc.sampleCount = HgiSampleCount1;

    HgiTextureHandle yTexture =
        hgiMetal->CreateTextureFromIOSurface(yDesc, surface, 0);
    HgiTextureHandle cbcrTexture =
        hgiMetal->CreateTextureFromIOSurface(cbcrDesc, surface, 1);
    if (!yTexture || !cbcrTexture) {
        if (yTexture) {
            hgi->DestroyTexture(&yTexture);
        }
        if (cbcrTexture) {
            hgi->DestroyTexture(&cbcrTexture);
        }
        return false;
    }

    const TfToken shaderPath = GetPluginVideoShaderPath();
    if (shaderPath.IsEmpty()) {
        hgi->DestroyTexture(&yTexture);
        hgi->DestroyTexture(&cbcrTexture);
        return false;
    }
    HdStResourceRegistry * const resourceRegistry =
        textureObject->GetResourceRegistry();
    if (!resourceRegistry) {
        hgi->DestroyTexture(&yTexture);
        hgi->DestroyTexture(&cbcrTexture);
        return false;
    }
    HdStGLSLProgramSharedPtr const computeProgram =
        HdStGLSLProgram::GetComputeProgram(
            shaderPath,
            TfToken("videoTextureYCbCrToRGBA"),
            std::string(),
            resourceRegistry,
            [](HgiShaderFunctionDesc &computeDesc) {
                computeDesc.debugName = "HdDynamicVideoYCbCrToRGBA";
                computeDesc.shaderStage = HgiShaderStageCompute;
                computeDesc.computeDescriptor.localSize =
                    GfVec3i(8, 8, 1);
                HgiShaderFunctionAddTexture(
                    &computeDesc, "yTexture",
                    0, 2, HgiFormatUNorm8,
                    HgiShaderTextureTypeTexture);
                HgiShaderFunctionAddTexture(
                    &computeDesc, "cbcrTexture",
                    1, 2, HgiFormatUNorm8Vec2,
                    HgiShaderTextureTypeTexture);
                HgiShaderFunctionAddWritableTexture(
                    &computeDesc, "outTexture",
                    2, 2, HgiFormatFloat16Vec4);
                HgiShaderFunctionAddConstantParam(
                    &computeDesc, "inputIs420", "int");
                HgiShaderFunctionAddStageInput(
                    &computeDesc, "hd_GlobalInvocationID", "uvec3",
                    HgiShaderKeywordTokens->hdGlobalInvocationID);
            });
    if (!computeProgram) {
        hgi->DestroyTexture(&yTexture);
        hgi->DestroyTexture(&cbcrTexture);
        return false;
    }

    HgiTextureDesc outDesc;
    outDesc.debugName = "HdDynamicVideoRGBA";
    outDesc.type = HgiTextureType2D;
    outDesc.format = HgiFormatFloat16Vec4;
    outDesc.dimensions = GfVec3i(int(yWidth), int(yHeight), 1);
    outDesc.layerCount = 1;
    outDesc.mipLevels = 1;
    outDesc.sampleCount = HgiSampleCount1;
    outDesc.usage =
        HgiTextureUsageBitsShaderRead | HgiTextureUsageBitsShaderWrite;
    textureObject->CreateTexture(outDesc);
    if (!textureObject->GetTexture()) {
        hgi->DestroyTexture(&yTexture);
        hgi->DestroyTexture(&cbcrTexture);
        return false;
    }

    HgiSamplerDesc samplerDesc;
    samplerDesc.debugName = "HdDynamicVideoNearestSampler";
    HgiSamplerHandle nearestSampler = hgi->CreateSampler(samplerDesc);

    HgiResourceBindingsDesc resourceDesc;
    resourceDesc.debugName = "HdDynamicVideoYCbCrToRGBA";

    HgiTextureBindDesc yBind;
    yBind.bindingIndex = 0;
    yBind.stageUsage = HgiShaderStageCompute;
    yBind.writable = false;
    yBind.textures.push_back(yTexture);
    yBind.samplers.push_back(nearestSampler);
    yBind.resourceType = HgiBindResourceTypeCombinedSamplerImage;
    resourceDesc.textures.push_back(std::move(yBind));

    HgiTextureBindDesc cbcrBind;
    cbcrBind.bindingIndex = 1;
    cbcrBind.stageUsage = HgiShaderStageCompute;
    cbcrBind.writable = false;
    cbcrBind.textures.push_back(cbcrTexture);
    cbcrBind.samplers.push_back(nearestSampler);
    cbcrBind.resourceType = HgiBindResourceTypeCombinedSamplerImage;
    resourceDesc.textures.push_back(std::move(cbcrBind));

    HgiTextureBindDesc outBind;
    outBind.bindingIndex = 2;
    outBind.stageUsage = HgiShaderStageCompute;
    outBind.writable = true;
    outBind.textures.push_back(textureObject->GetTexture());
    outBind.samplers.push_back(nearestSampler);
    outBind.resourceType = HgiBindResourceTypeStorageImage;
    resourceDesc.textures.push_back(std::move(outBind));

    HgiResourceBindingsHandle resourceBindings =
        hgi->CreateResourceBindings(resourceDesc);

    struct Uniforms {
        int32_t inputIs420;
    } uniform;
    uniform.inputIs420 = inputIs420 ? 1 : 0;

    HgiComputePipelineDesc pipelineDesc;
    pipelineDesc.debugName = "HdDynamicVideoYCbCrToRGBA";
    pipelineDesc.shaderProgram = computeProgram->GetProgram();
    pipelineDesc.shaderConstantsDesc.byteSize = sizeof(uniform);
    HgiComputePipelineHandle pipeline =
        hgi->CreateComputePipeline(pipelineDesc);

    HgiComputeCmds * const computeCmds =
        resourceRegistry->GetGlobalComputeCmds();
    computeCmds->PushDebugGroup("HdDynamicVideoYCbCrToRGBA");
    computeCmds->BindResources(resourceBindings);
    computeCmds->BindPipeline(pipeline);
    computeCmds->SetConstantValues(
        pipeline, 0, sizeof(uniform), &uniform);
    constexpr int localSize = 8;
    computeCmds->Dispatch(
        ((int(yWidth) + localSize - 1) / localSize) * localSize,
        ((int(yHeight) + localSize - 1) / localSize) * localSize);
    computeCmds->PopDebugGroup();

    // Prototype completion path: wait for the conversion dispatch before
    // releasing the temporary IOSurface-backed plane textures and before
    // signaling the scheduler that the GPU lease is complete.
    resourceRegistry->SubmitComputeWork(
        HgiSubmitWaitTypeWaitUntilCompleted);

    hgi->DestroyComputePipeline(&pipeline);
    hgi->DestroyResourceBindings(&resourceBindings);
    hgi->DestroySampler(&nearestSampler);
    hgi->DestroyTexture(&yTexture);
    hgi->DestroyTexture(&cbcrTexture);
    return true;
}
} // namespace

bool HdStCommitGpuVideoLease(
    HdStDynamicUvTextureObject *textureObject,
    const PlanePayload &plane)
{
    return CommitGpuYCbCrLease(textureObject, plane);
}

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE
