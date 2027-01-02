//
// Copyright 2026
//
// Storm video playback smoke test: files provider -> contract scheduler ->
// hdSt adapter GPU zero-copy conversion / CPU fallback, plus USD material
// rendering, readiness/preroll/scrub/no-recommit/no-leak checks.
#include "usdDynamicTextures/FileVideoProvider.h"
#include "usdDynamicTextures/HdStSession.h"

#include "pxr/imaging/hdSt/dynamicUvTextureObject.h"
#include "pxr/imaging/hdSt/resourceRegistry.h"
#include "pxr/imaging/hdSt/subtextureIdentifier.h"
#include "pxr/imaging/hdSt/textureCpuData.h"
#include "pxr/imaging/hdSt/textureHandle.h"
#include "pxr/imaging/hdSt/textureHandleRegistry.h"
#include "pxr/imaging/hdSt/textureIdentifier.h"
#include "pxr/imaging/hdSt/textureObject.h"
#include "pxr/imaging/hdSt/textureUtils.h"

#include "pxr/imaging/hgi/hgi.h"
#include "pxr/imaging/hgi/texture.h"
#include "pxr/imaging/hgi/tokens.h"

#include "pxr/imaging/hd/aov.h"
#include "pxr/imaging/hd/driver.h"
#include "pxr/imaging/hd/renderIndex.h"
#include "pxr/imaging/hd/tokens.h"
#include "pxr/imaging/hdSt/renderDelegate.h"

#include "pxr/imaging/garch/glDebugWindow.h"
#include "pxr/imaging/glf/simpleLight.h"
#include "pxr/imaging/glf/simpleLightingContext.h"
#include "pxr/imaging/glf/simpleMaterial.h"

#include "pxr/usd/usd/stage.h"
#include "pxr/usd/usdGeom/mesh.h"
#include "pxr/usd/usdGeom/tokens.h"
#include "pxr/usd/usdShade/material.h"
#include "pxr/usd/usdShade/materialBindingAPI.h"
#include "pxr/usd/usdShade/shader.h"

#include "pxr/usdImaging/usdImagingGL/engine.h"

#include "pxr/base/arch/fileSystem.h"
#include "pxr/base/gf/frustum.h"
#include "pxr/base/gf/half.h"
#include "pxr/base/gf/matrix4d.h"
#include "pxr/base/gf/vec3d.h"
#include "pxr/base/gf/vec4f.h"
#include "pxr/base/tf/errorMark.h"
#include "pxr/base/vt/value.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace UsdDynamicTextures;

#ifndef DYNTEX_TEST_MEDIA_DIR
#define DYNTEX_TEST_MEDIA_DIR "testdata"
#endif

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

double NowSeconds()
{
    return std::chrono::duration<double>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string MediaPath(const char *name)
{
    return std::string(DYNTEX_TEST_MEDIA_DIR) + "/" + name;
}

struct FrameSample
{
    float avgR = 0.0f;
    float avgG = 0.0f;
    float avgB = 0.0f;
    float maxR = 0.0f;
    float maxG = 0.0f;
    float maxB = 0.0f;
};

FrameSample SampleFloat16Texture(
    Hgi *hgi,
    const HgiTextureHandle &texture)
{
    FrameSample sample;
    if (!hgi || !texture) {
        return sample;
    }
    const HgiTextureDesc &desc = texture->GetDescriptor();
    const int width = desc.dimensions[0];
    const int height = desc.dimensions[1];
    if (width <= 0 || height <= 0) {
        return sample;
    }
    size_t bufferSize = 0;
    HdStTextureUtils::AlignedBuffer<uint16_t> buffer =
        HdStTextureUtils::HgiTextureReadback<uint16_t>(
            hgi, texture, &bufferSize);
    const size_t pixels = size_t(width) * size_t(height);
    if (!buffer.get() || bufferSize < pixels * 4u * sizeof(uint16_t)) {
        return sample;
    }
    double r = 0.0, g = 0.0, b = 0.0;
    for (size_t i = 0; i < pixels; ++i) {
        float rgb[3];
        for (int c = 0; c < 3; ++c) {
            GfHalf h;
            h.setBits(buffer.get()[i * 4u + size_t(c)]);
            rgb[c] = float(h);
        }
        r += rgb[0];
        g += rgb[1];
        b += rgb[2];
        sample.maxR = std::max(sample.maxR, rgb[0]);
        sample.maxG = std::max(sample.maxG, rgb[1]);
        sample.maxB = std::max(sample.maxB, rgb[2]);
    }
    sample.avgR = float(r / double(pixels));
    sample.avgG = float(g / double(pixels));
    sample.avgB = float(b / double(pixels));
    return sample;
}

bool CommitUntilTexture(
    HdSt_TextureHandleRegistry &handles,
    const std::shared_ptr<HdDynamicTextureSession> &session,
    const HdStTextureHandleSharedPtr &handle,
    HdStDynamicUvTextureObject **outObject,
    double timeoutSeconds = 5.0)
{
    const auto deadline = NowSeconds() + timeoutSeconds;
    while (NowSeconds() < deadline) {
        session->GetResolver()->PrepareFrame();
        handles.Commit();
        auto object = std::dynamic_pointer_cast<HdStDynamicUvTextureObject>(
            handle->GetTextureObject());
        if (object && object->GetTexture() && object->GetTexture().Get() &&
            session->GetScheduler().GetStats().bindNewLeaseCount >= 1 &&
            object->GetTexture()->GetDescriptor().dimensions ==
                GfVec3i(64, 48, 1)) {
            if (outObject) {
                *outObject = object.get();
            }
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

void TestGpuAdapterCommit()
{
    const std::string videoPath = MediaPath("file_video_h264.mov");
    std::unique_ptr<Hgi> hgi = Hgi::CreatePlatformDefaultHgi();
    Expect(bool(hgi), "created Hgi for Storm video adapter test");
    if (!hgi) {
        return;
    }

    auto session = CreateHdDynamicTextureSession();
    RegisterFileVideoProvider(session->GetRegistry());
    HdStResourceRegistry resourceRegistry(hgi.get());
    resourceRegistry.SetDynamicTextureResolver(session->GetResolver());

    HdStTextureIdentifier id;
    VtValue fallback;
    const std::string resolverPath = "file-video://" + videoPath;
    Expect(session->GetResolver()->ResolveTextureIdentifier(
               resolverPath, fallback, &id),
           "resolver claims file-video path through hdSt adapter");

    HdSt_TextureHandleRegistry handles(&resourceRegistry);
    HdStTextureHandleSharedPtr handle = handles.AllocateTextureHandle(
        id, HdStTextureType::Uv,
        HdSamplerParameters(
            HdWrapClamp, HdWrapClamp, HdWrapClamp,
            HdMinFilterNearest, HdMagFilterNearest),
        /*memoryRequest=*/0, HdStShaderCodePtr());
    Expect(bool(handle), "allocate dynamic video texture handle");

    FrameContext ctx;
    ctx.defaultTargetTime = 0.0;
    ctx.nowSeconds = 0.0;
    session->SetFrameContext(ctx);
    HdStDynamicUvTextureObject *object = nullptr;
    const double t0 = NowSeconds();
    const bool committed =
        CommitUntilTexture(handles, session, handle, &object, 5.0);
    const double firstCommitSeconds = NowSeconds() - t0;
    Expect(committed && object != nullptr,
           "GPU zero-copy video texture committed through hdSt adapter");
    if (object && object->GetTexture()) {
        const HgiTextureDesc &desc = object->GetTexture()->GetDescriptor();
        Expect(desc.dimensions == GfVec3i(64, 48, 1),
               "Storm video output texture dimensions");
        Expect(desc.format == HgiFormatFloat16Vec4,
               "Storm video output texture format");
        const FrameSample sample0 =
            SampleFloat16Texture(hgi.get(), object->GetTexture());
        Expect(sample0.avgR + sample0.avgG + sample0.avgB > 0.02f ||
                   sample0.maxR + sample0.maxG + sample0.maxB > 0.1f,
               "GPU converted video frame has non-black pixels");

        // Same target: no new generation / no recommit churn.
        const auto statsBefore = session->GetScheduler().GetStats();
        session->GetResolver()->PrepareFrame();
        handles.Commit();
        const auto statsAfter = session->GetScheduler().GetStats();
        Expect(statsAfter.bindNewLeaseCount ==
                   statsBefore.bindNewLeaseCount,
               "same target does not rebind video texture");
        Expect(object->GetTexture() && object->IsValid(),
               "video texture remains valid on same-target commit");

        // Advance to frame 10: converted pixels must change and old lease
        // retire without leaks.
        ctx.defaultTargetTime = 10.0 / 24.0;
        ctx.nowSeconds = ctx.defaultTargetTime;
        session->SetFrameContext(ctx);
        const double t1 = NowSeconds();
        bool updated = false;
        const auto deadline = NowSeconds() + 5.0;
        while (NowSeconds() < deadline) {
            session->GetResolver()->PrepareFrame();
            handles.Commit();
            if (session->GetScheduler().GetStats().bindNewLeaseCount >= 2) {
                updated = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const double secondFrameSeconds = NowSeconds() - t1;
        Expect(updated, "advancing target binds new video generation");
        const FrameSample sample10 =
            SampleFloat16Texture(hgi.get(), object->GetTexture());
        const float diff =
            std::fabs(sample10.avgR - sample0.avgR) +
            std::fabs(sample10.avgG - sample0.avgG) +
            std::fabs(sample10.avgB - sample0.avgB);
        Expect(diff > 0.005f,
               "advanced video frame has different converted pixels");

        const SchedulerStats stats = session->GetScheduler().GetStats();
        Expect(stats.leasesOutstanding == 1,
               "only current video lease remains outstanding after update");

        // Drop texture handle; destructor must unregister and release leases.
        handle.reset();
        object = nullptr;
        handles.GarbageCollect();
        Expect(session->GetScheduler().GetStats().leasesOutstanding == 0,
               "destroying video texture releases all leases");
        std::printf(
            "video storm adapter: firstCommit=%.3fs nextFrame=%.3fs "
            "prepared=%llu prefetches=%llu\n",
            firstCommitSeconds, secondFrameSeconds,
            (unsigned long long)session->GetScheduler().GetStats().framesPrepared,
            (unsigned long long)session->GetScheduler().GetStats().prefetchIssued);
    }
}

FrameSample SampleAovTexture(
    Hgi *hgi,
    UsdImagingGLEngine &engine)
{
    HgiTextureHandle texture = engine.GetAovTexture(HdAovTokens->color);
    FrameSample sample;
    if (!hgi || !texture) {
        return sample;
    }
    const HgiTextureDesc &desc = texture->GetDescriptor();
    if (desc.format == HgiFormatFloat16Vec4) {
        return SampleFloat16Texture(hgi, texture);
    }
    if (desc.format == HgiFormatFloat32Vec4) {
        size_t bufferSize = 0;
        HdStTextureUtils::AlignedBuffer<uint32_t> buffer =
            HdStTextureUtils::HgiTextureReadback<uint32_t>(
                hgi, texture, &bufferSize);
        const size_t pixels =
            size_t(desc.dimensions[0]) * size_t(desc.dimensions[1]);
        if (!buffer.get() || bufferSize < pixels * 4u * sizeof(float)) {
            return sample;
        }
        const float *data = reinterpret_cast<const float *>(buffer.get());
        double r = 0.0, g = 0.0, b = 0.0;
        for (size_t i = 0; i < pixels; ++i) {
            r += data[i * 4u + 0];
            g += data[i * 4u + 1];
            b += data[i * 4u + 2];
            sample.maxR = std::max(sample.maxR, data[i * 4u + 0]);
            sample.maxG = std::max(sample.maxG, data[i * 4u + 1]);
            sample.maxB = std::max(sample.maxB, data[i * 4u + 2]);
        }
        sample.avgR = float(r / double(pixels));
        sample.avgG = float(g / double(pixels));
        sample.avgB = float(b / double(pixels));
    }
    return sample;
}

float SampleDifference(const FrameSample &a, const FrameSample &b)
{
    return std::fabs(a.avgR - b.avgR) +
           std::fabs(a.avgG - b.avgG) +
           std::fabs(a.avgB - b.avgB);
}

void SetEngineCamera(
    UsdImagingGLEngine &engine,
    int width,
    int height,
    double cameraZ = 4.0)
{
    GfFrustum frustum;
    frustum.SetPerspective(45.0, double(width) / double(height),
        0.1, 100.0);
    GfMatrix4d viewMatrix;
    viewMatrix.SetIdentity();
    viewMatrix *= GfMatrix4d().SetTranslate(GfVec3d(0.0, 0.0, -cameraZ));
    engine.SetCameraState(viewMatrix, frustum.ComputeProjectionMatrix());
    engine.SetRenderViewport(GfVec4d(0, 0, width, height));
}

std::string WriteTempVideoScene(
    const std::string &videoPath,
    const std::string &label)
{
    const std::string dir = ArchMakeTmpSubdir(
        ArchGetTmpDir(), "dyntexVideoStorm" + label);
    if (dir.empty()) {
        return std::string();
    }
    const std::string scenePath = dir + "/scene.usda";
    std::ofstream out(scenePath);
    out << "#usda 1.0\n"
           "(\n"
           "    defaultPrim = \"World\"\n"
           "    framesPerSecond = 24\n"
           "    startTimeCode = 0\n"
           "    endTimeCode = 24\n"
           "    timeCodesPerSecond = 24\n"
           "    upAxis = \"Y\"\n"
           ")\n"
           "def Xform \"World\"\n"
           "{\n"
           "    def Scope \"Materials\"\n"
           "    {\n"
           "        def Material \"VideoMaterial\"\n"
           "        {\n"
           "            token outputs:surface.connect = </World/Materials/VideoMaterial/PreviewSurface.outputs:surface>\n"
           "            def Shader \"PreviewSurface\"\n"
           "            {\n"
           "                uniform token info:id = \"UsdPreviewSurface\"\n"
           "                color3f inputs:diffuseColor.connect = </World/Materials/VideoMaterial/DiffuseTexture.outputs:rgb>\n"
           "                float inputs:roughness = 1.0\n"
           "                token outputs:surface\n"
           "            }\n"
           "            def Shader \"DiffuseTexture\"\n"
           "            {\n"
           "                uniform token info:id = \"UsdUVTexture\"\n"
           "                asset inputs:file = @"
        << videoPath
        << "@\n"
           "                float2 inputs:st.connect = </World/Materials/VideoMaterial/PrimvarReader.outputs:result>\n"
           "                token inputs:wrapS = \"clamp\"\n"
           "                token inputs:wrapT = \"clamp\"\n"
           "                float3 outputs:rgb\n"
           "            }\n"
           "            def Shader \"PrimvarReader\"\n"
           "            {\n"
           "                uniform token info:id = \"UsdPrimvarReader_float2\"\n"
           "                token inputs:varname = \"st\"\n"
           "                float2 outputs:result\n"
           "            }\n"
           "        }\n"
           "    }\n"
           "    def Mesh \"Card\" (prepend apiSchemas = [\"MaterialBindingAPI\"])\n"
           "    {\n"
           "        uniform bool doubleSided = 1\n"
           "        float3[] extent = [(-1.0, -0.75, 0), (1.0, 0.75, 0)]\n"
           "        int[] faceVertexCounts = [4]\n"
           "        int[] faceVertexIndices = [0, 1, 2, 3]\n"
           "        rel material:binding = </World/Materials/VideoMaterial>\n"
           "        normal3f[] normals = [(0, 0, 1), (0, 0, 1), (0, 0, 1), (0, 0, 1)] (interpolation = \"vertex\")\n"
           "        point3f[] points = [(-1.0, -0.75, 0), (1.0, -0.75, 0), (1.0, 0.75, 0), (-1.0, 0.75, 0)]\n"
           "        texCoord2f[] primvars:st = [(0, 0), (1, 0), (1, 1), (0, 1)] (interpolation = \"vertex\")\n"
           "        uniform token subdivisionScheme = \"none\"\n"
           "    }\n"
           "}\n";
    out.close();
    return scenePath;
}

void ConfigureEngineLighting(UsdImagingGLEngine &engine)
{
    GlfSimpleLightingContextRefPtr lighting =
        GlfSimpleLightingContext::New();
    GlfSimpleLight light;
    light.SetPosition(GfVec4f(0.0f, 0.0f, 4.0f, 0.0f));
    light.SetDiffuse(GfVec4f(1.0f, 1.0f, 1.0f, 1.0f));
    light.SetAmbient(GfVec4f(0.1f, 0.1f, 0.1f, 1.0f));
    light.SetSpecular(GfVec4f(0.0f, 0.0f, 0.0f, 1.0f));
    GlfSimpleLightVector lights;
    lights.push_back(light);
    lighting->SetLights(lights);

    GlfSimpleMaterial material;
    material.SetAmbient(GfVec4f(0.2f, 0.2f, 0.2f, 1.0f));
    material.SetDiffuse(GfVec4f(0.8f, 0.8f, 0.8f, 1.0f));
    material.SetSpecular(GfVec4f(0.0f, 0.0f, 0.0f, 1.0f));
    material.SetShininess(0.0f);
    lighting->SetMaterial(material);
    lighting->SetSceneAmbient(GfVec4f(0.2f, 0.2f, 0.2f, 1.0f));
    engine.SetLightingState(lighting);
}

void RunStormUsdRender(
    const std::string &assetPath,
    const std::string &label)
{
    const std::string scenePath =
        WriteTempVideoScene(assetPath, label);
    Expect(!scenePath.empty(), "write temporary video Storm USD scene");
    if (scenePath.empty()) {
        return;
    }

    GarchGLDebugWindow window("DynTex Video Storm", 256, 256);
    window.Init();

    std::unique_ptr<Hgi> hgi = Hgi::CreatePlatformDefaultHgi();
    Expect(bool(hgi), "created Hgi for Storm USD render test");
    if (!hgi) {
        return;
    }
    HdDriver hgiDriver{HgiTokens->renderDriver, VtValue(hgi.get())};

    auto session = CreateHdDynamicTextureSession();
    RegisterFileVideoProvider(session->GetRegistry());

    // Create a second HdStRenderDelegate on the same Hgi to obtain the shared
    // session resource registry and install the dynamic texture resolver
    // before the UsdImagingGLEngine's Storm delegate uses it.
    {
    HdStRenderDelegate helperDelegate;
    std::unique_ptr<HdRenderIndex> helperIndex(
        HdRenderIndex::New(&helperDelegate, {&hgiDriver}));
    Expect(bool(helperIndex), "created helper render index for resolver");
    auto resourceRegistry = std::static_pointer_cast<HdStResourceRegistry>(
        helperIndex->GetResourceRegistry());
    resourceRegistry->SetDynamicTextureResolver(session->GetResolver());

    {
        UsdStageRefPtr stage = UsdStage::Open(scenePath);
        Expect(bool(stage), "open temporary video USD stage");
        if (!stage) {
            return;
        }

        UsdImagingGLEngine::Parameters engineParams;
        engineParams.driver = hgiDriver;
        engineParams.rootPath = SdfPath::AbsoluteRootPath();
        UsdImagingGLEngine engine(engineParams);
        ConfigureEngineLighting(engine);
        const int width = 256;
        const int height = 256;
        SetEngineCamera(engine, width, height);
        engine.SetRendererAov(HdAovTokens->color);

        UsdImagingGLRenderParams renderParams;
        renderParams.drawMode = UsdImagingGLDrawMode::DRAW_SHADED_SMOOTH;
        renderParams.clearColor = GfVec4f(0.02f, 0.02f, 0.02f, 1.0f);
        renderParams.enableLighting = true;
        renderParams.enableSceneMaterials = true;

        auto renderAt = [&](int frameIndex,
                            uint64_t minBinds,
                            bool playing,
                            FrameSample *outSample) -> SchedulerStats {
            FrameContext ctx;
            ctx.defaultTargetTime = double(frameIndex) / 24.0;
            ctx.defaultTolerance = 0.02;
            ctx.nowSeconds = ctx.defaultTargetTime;
            ctx.playing = playing;
            ctx.playbackRate = 1.0;
            session->SetFrameContext(ctx);
            renderParams.frame = UsdTimeCode(frameIndex);
            const auto deadline = NowSeconds() + 5.0;
            while (NowSeconds() < deadline) {
                engine.Render(stage->GetPseudoRoot(), renderParams);
                const SchedulerStats stats =
                    session->GetScheduler().GetStats();
                if (stats.bindNewLeaseCount >= minBinds) {
                    if (outSample) {
                        *outSample = SampleAovTexture(hgi.get(), engine);
                    }
                    return stats;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            if (outSample) {
                *outSample = SampleAovTexture(hgi.get(), engine);
            }
            return session->GetScheduler().GetStats();
        };

        const double firstFrameStart = NowSeconds();
        FrameSample frame0Sample;
        const auto stats0 = renderAt(0, 1, true, &frame0Sample);
        const double firstFrameSeconds = NowSeconds() - firstFrameStart;
        Expect(frame0Sample.maxR + frame0Sample.maxG +
                   frame0Sample.maxB > 0.5f,
               "Storm rendered visible first video frame");
        Expect(stats0.fallbackUsedCount >= 1,
               "Storm showed fallback while first video frame was pending");
        Expect(stats0.bindNewLeaseCount >= 1,
               "Storm bound first decoded video lease");

        // Camera-only tumble: same stage/source target must not re-decode or
        // rebind a video generation.
        SetEngineCamera(engine, width, height, 4.25);
        FrameSample sameTargetSample;
        const auto statsSame = renderAt(
            0, stats0.bindNewLeaseCount, false, &sameTargetSample);
        Expect(statsSame.bindNewLeaseCount == stats0.bindNewLeaseCount,
               "camera tumble with unchanged target does not bind new lease");
        Expect(statsSame.prefetchIssued == stats0.prefetchIssued,
               "camera tumble does not prefetch new video frame");
        SetEngineCamera(engine, width, height, 4.0);

        // Hold last ready frame while next target is pending (artificial
        // decodeDelayMs in the asset query keeps the worker pending during
        // this single Render call).
        FrameContext holdCtx;
        holdCtx.defaultTargetTime = 4.0 / 24.0;
        holdCtx.defaultTolerance = 0.02;
        holdCtx.nowSeconds = 4.0 / 24.0;
        session->SetFrameContext(holdCtx);
        renderParams.frame = UsdTimeCode(4);
        engine.Render(stage->GetPseudoRoot(), renderParams);
        const auto statsPending = session->GetScheduler().GetStats();
        const bool stillPending =
            statsPending.bindNewLeaseCount == stats0.bindNewLeaseCount;
        if (stillPending) {
            const FrameSample heldSample =
                SampleAovTexture(hgi.get(), engine);
            Expect(SampleDifference(frame0Sample, heldSample) < 0.01f,
                   "hold-last-ready keeps previous video frame while pending");
        } else {
            Expect(statsPending.bindNewLeaseCount ==
                       stats0.bindNewLeaseCount + 1,
                   "delayed target unexpectedly skipped pending state");
        }

        FrameSample frame4Sample;
        const auto stats4 = renderAt(
            4, stats0.bindNewLeaseCount + 1, false, &frame4Sample);
        Expect(stats4.bindNewLeaseCount > stats0.bindNewLeaseCount,
               "Storm binds new generation after pending decode");
        Expect(SampleDifference(frame0Sample, frame4Sample) > 0.005f,
               "Storm rendered AOV changes on frame 4");

        // Advance to frame 8: new generation, decoded pixels change.
        FrameSample frame8Sample;
        const auto stats8 = renderAt(
            8, stats4.bindNewLeaseCount + 1, false, &frame8Sample);
        Expect(stats8.bindNewLeaseCount > stats4.bindNewLeaseCount,
               "Storm binds new generation on frame advance");
        Expect(SampleDifference(frame4Sample, frame8Sample) > 0.005f,
               "Storm rendered AOV changes on video frame advance");

        // Rapid scrub: target jumps; final frame wins and lease accounting
        // stays bounded.
        FrameContext scrubCtx;
        scrubCtx.defaultTolerance = 0.02;
        scrubCtx.nowSeconds = 12.0 / 24.0;
        session->SetFrameContext(scrubCtx);
        renderParams.frame = UsdTimeCode(12);
        engine.Render(stage->GetPseudoRoot(), renderParams);
        scrubCtx.nowSeconds = 4.0 / 24.0;
        session->SetFrameContext(scrubCtx);
        renderParams.frame = UsdTimeCode(4);
        engine.Render(stage->GetPseudoRoot(), renderParams);
        scrubCtx.nowSeconds = 16.0 / 24.0;
        session->SetFrameContext(scrubCtx);
        renderParams.frame = UsdTimeCode(16);
        engine.Render(stage->GetPseudoRoot(), renderParams);
        FrameSample frame16Sample;
        const auto stats16 = renderAt(
            16, stats8.bindNewLeaseCount + 1, false, &frame16Sample);
        Expect(stats16.bindNewLeaseCount > stats8.bindNewLeaseCount,
               "scrub binds final video generation");
        Expect(stats16.leasesOutstanding <= 2,
               "scrub keeps video lease count bounded");
        Expect(SampleDifference(frame8Sample, frame16Sample) > 0.005f,
               "scrub final AOV differs from frame 8");

        const SchedulerStats finalStats =
            session->GetScheduler().GetStats();
        std::printf(
            "video storm USD [%s]: firstFrame=%.3fs binds=%llu "
            "fallbacks=%llu prefetches=%llu dropped=%llu outstanding=%llu "
            "prepared=%llu prerollMiss=%llu late=%llu\n",
            label.c_str(), firstFrameSeconds,
            (unsigned long long)finalStats.bindNewLeaseCount,
            (unsigned long long)finalStats.fallbackUsedCount,
            (unsigned long long)finalStats.prefetchIssued,
            (unsigned long long)finalStats.requestsDropped,
            (unsigned long long)finalStats.leasesOutstanding,
            (unsigned long long)finalStats.framesPrepared,
            (unsigned long long)finalStats.prerollMissCount,
            (unsigned long long)finalStats.lateFrameCount);
    }
    } // helper delegate/render index/resource registry scope

    // Engine and shared registry destruction must unregister the texture and
    // drop every video lease.
    const SchedulerStats postDestroy = session->GetScheduler().GetStats();
    Expect(postDestroy.leasesOutstanding == 0,
           "video Storm teardown releases all leases");
    std::remove(scenePath.c_str());
    ArchRmDir(TfGetPathName(scenePath).c_str());
}

void TestLegacyAssetResolution()
{
    auto session = CreateHdDynamicTextureSession();
    RegisterFileVideoProvider(session->GetRegistry());
    const std::string plainVideoPath = MediaPath("file_video_h264.mov");
    VtValue fallback;

    HdStTextureIdentifier dynamicId;
    Expect(session->GetResolver()->ResolveTextureIdentifier(
               plainVideoPath, fallback, &dynamicId),
           "legacy plain .mov asset path resolves to dynamic source");
    Expect(dynamic_cast<const HdStDynamicUvSubtextureIdentifier *>(
               dynamicId.GetSubtextureIdentifier()) != nullptr,
           "legacy plain path carries dynamic subtexture id");
    Expect(dynamicId.GetFilePath() == TfToken(plainVideoPath),
           "legacy plain path keeps original asset path as texture id");

    HdStTextureIdentifier fileUriId;
    Expect(session->GetResolver()->ResolveTextureIdentifier(
               "file://" + plainVideoPath, fallback, &fileUriId),
           "legacy file:// video URI resolves to dynamic source");

    HdStTextureIdentifier cpuQueryId;
    Expect(session->GetResolver()->ResolveTextureIdentifier(
               plainVideoPath + "?backend=cpu", fallback, &cpuQueryId),
           "legacy video path with query options resolves to dynamic source");

    HdStTextureIdentifier staticId;
    Expect(!session->GetResolver()->ResolveTextureIdentifier(
               MediaPath("static_albedo.png"), fallback, &staticId),
           "stock static image asset path falls through unchanged");

    HdStTextureIdentifier unknownId;
    Expect(!session->GetResolver()->ResolveTextureIdentifier(
               "unknown://source.mov", fallback, &unknownId),
           "unknown non-dynamic URI scheme falls through");

    HdStTextureIdentifier missingId;
    Expect(!session->GetResolver()->ResolveTextureIdentifier(
               MediaPath("missing_clip.mov"), fallback, &missingId),
           "missing legacy video path fails resolution explicitly");

    Expect(FileVideoSource::HasVideoFileExtension("CLIP.MOV"),
           "legacy extension check is case-insensitive");
    Expect(!FileVideoSource::HasVideoFileExtension("albedo.png"),
           "legacy extension check rejects static image extensions");
}

std::string WriteTempBackPlateScene(
    const std::string &videoPath,
    const std::string &label)
{
    const std::string dir = ArchMakeTmpSubdir(
        ArchGetTmpDir(), "dyntexVideoBackPlate" + label);
    if (dir.empty()) {
        return std::string();
    }
    const std::string scenePath = dir + "/scene.usda";
    std::ofstream out(scenePath);
    out << "#usda 1.0\n"
           "(\n"
           "    defaultPrim = \"World\"\n"
           "    framesPerSecond = 24\n"
           "    startTimeCode = 0\n"
           "    endTimeCode = 24\n"
           "    timeCodesPerSecond = 24\n"
           "    upAxis = \"Y\"\n"
           ")\n"
           "def Xform \"World\"\n"
           "{\n"
           "    def Camera \"main_cam\" (\n"
           "        prepend apiSchemas = [\"BackPlateAPI:plate\"]\n"
           "    )\n"
           "    {\n"
           "        float2 clippingRange = (0.1, 100)\n"
           "        float focalLength = 50\n"
           "        float focusDistance = 4\n"
           "        float horizontalAperture = 36\n"
           "        float verticalAperture = 20.25\n"
           "        asset backPlate:plate:image = @"
        << videoPath
        << "@\n"
           "        token backPlate:plate:plateVisibility = \"solo\"\n"
           "        float3 xformOp:translate = (0, 0, 4)\n"
           "        uniform token[] xformOpOrder = [\"xformOp:translate\"]\n"
           "    }\n"
           "}\n";
    out.close();
    return scenePath;
}

void RunStormBackPlateRender(const std::string &assetPath)
{
    const std::string scenePath =
        WriteTempBackPlateScene(assetPath, "rgb");
    Expect(!scenePath.empty(), "write temporary BackPlate video USD scene");
    if (scenePath.empty()) {
        return;
    }

    GarchGLDebugWindow window("DynTex BackPlate Storm", 256, 256);
    window.Init();

    std::unique_ptr<Hgi> hgi = Hgi::CreatePlatformDefaultHgi();
    Expect(bool(hgi), "created Hgi for BackPlate Storm test");
    if (!hgi) {
        return;
    }
    HdDriver hgiDriver{HgiTokens->renderDriver, VtValue(hgi.get())};

    auto session = CreateHdDynamicTextureSession();
    RegisterFileVideoProvider(session->GetRegistry());

    {
        HdStRenderDelegate helperDelegate;
        std::unique_ptr<HdRenderIndex> helperIndex(
            HdRenderIndex::New(&helperDelegate, {&hgiDriver}));
        auto resourceRegistry = std::static_pointer_cast<HdStResourceRegistry>(
            helperIndex->GetResourceRegistry());
        resourceRegistry->SetDynamicTextureResolver(session->GetResolver());

        UsdStageRefPtr stage = UsdStage::Open(scenePath);
        Expect(bool(stage), "open temporary BackPlate video USD stage");
        if (stage) {
            UsdImagingGLEngine::Parameters engineParams;
            engineParams.driver = hgiDriver;
            engineParams.rootPath = SdfPath::AbsoluteRootPath();
            UsdImagingGLEngine engine(engineParams);
            ConfigureEngineLighting(engine);
            const int width = 256;
            const int height = 256;
            SetEngineCamera(engine, width, height);
            engine.SetRendererAov(HdAovTokens->color);

            UsdImagingGLRenderParams renderParams;
            renderParams.drawMode = UsdImagingGLDrawMode::DRAW_SHADED_SMOOTH;
            renderParams.clearColor = GfVec4f(0.02f, 0.02f, 0.02f, 1.0f);
            renderParams.enableLighting = true;
            renderParams.enableSceneMaterials = true;

            auto renderAt = [&](int frameIndex,
                                uint64_t minBinds,
                                FrameSample *outSample) -> SchedulerStats {
                FrameContext ctx;
                ctx.defaultTargetTime = double(frameIndex) / 24.0;
                ctx.defaultTolerance = 0.02;
                ctx.nowSeconds = ctx.defaultTargetTime;
                session->SetFrameContext(ctx);
                renderParams.frame = UsdTimeCode(frameIndex);
                const auto deadline = NowSeconds() + 5.0;
                while (NowSeconds() < deadline) {
                    engine.Render(stage->GetPseudoRoot(), renderParams);
                    const SchedulerStats stats =
                        session->GetScheduler().GetStats();
                    if (stats.bindNewLeaseCount >= minBinds) {
                        engine.Render(stage->GetPseudoRoot(), renderParams);
                        if (outSample) {
                            *outSample = SampleAovTexture(hgi.get(), engine);
                        }
                        return stats;
                    }
                    std::this_thread::sleep_for(
                        std::chrono::milliseconds(2));
                }
                if (outSample) {
                    *outSample = SampleAovTexture(hgi.get(), engine);
                }
                return session->GetScheduler().GetStats();
            };

            FrameSample frame0;
            const auto stats0 = renderAt(0, 1, &frame0);
            Expect(frame0.maxR + frame0.maxG + frame0.maxB > 0.5f,
                   "BackPlateAPI RGB video renders visible first frame");
            Expect(stats0.bindNewLeaseCount >= 1,
                   "BackPlateAPI RGB image resolves through dynamic resolver");

            FrameSample frame8;
            const auto stats8 = renderAt(
                8, stats0.bindNewLeaseCount + 1, &frame8);
            Expect(stats8.bindNewLeaseCount > stats0.bindNewLeaseCount,
                   "BackPlateAPI RGB video binds new generation on advance");
            Expect(SampleDifference(frame0, frame8) > 0.005f,
                   "BackPlateAPI RGB rendered AOV changes with stage time");

            const SchedulerStats finalStats =
                session->GetScheduler().GetStats();
            std::printf(
                "video storm BackPlate [rgb]: binds=%llu outstanding=%llu\n",
                (unsigned long long)finalStats.bindNewLeaseCount,
                (unsigned long long)finalStats.leasesOutstanding);
        }
    }

    const SchedulerStats postDestroy = session->GetScheduler().GetStats();
    Expect(postDestroy.leasesOutstanding == 0,
           "BackPlate video teardown releases all leases");
    std::remove(scenePath.c_str());
    ArchRmDir(TfGetPathName(scenePath).c_str());
}

void TestStormUsdRender()
{
    const std::string videoPath = MediaPath("file_video_h264.mov");
    RunStormUsdRender(videoPath, "legacy");
    RunStormUsdRender(
        "file-video://" + videoPath + "?decodeDelayMs=100",
        "gpu");
    RunStormUsdRender(
        "file-video://" + videoPath + "?backend=cpu&decodeDelayMs=100",
        "cpu");
}

void TestLegacyCompat()
{
    TestLegacyAssetResolution();
    RunStormBackPlateRender(MediaPath("file_video_h264.mov"));
}

} // namespace

int main()
{
    TfErrorMark mark;

    TestGpuAdapterCommit();
    TestStormUsdRender();
    TestLegacyCompat();

    if (!mark.IsClean()) {
        std::fprintf(stderr, "FAILED: Tf errors present\n");
        ++g_failures;
    }
    if (g_failures != 0) {
        std::fprintf(stderr, "video storm smoke: %d/%d checks FAILED\n",
                     g_failures, g_checks);
        return 1;
    }
    std::printf("video storm smoke: OK (%d checks)\n", g_checks);
    return 0;
}
