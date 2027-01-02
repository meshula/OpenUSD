//
// Copyright 2026 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//
#include "pxr/pxr.h"

#include "pxr/imaging/hdSt/procTextureResolver.h"

#include "pxr/imaging/hdSt/dynamicUvTextureImplementation.h"
#include "pxr/imaging/hdSt/dynamicUvTextureObject.h"
#include "pxr/imaging/hdSt/renderDelegate.h"
#include "pxr/imaging/hdSt/resourceRegistry.h"
#include "pxr/imaging/hdSt/subtextureIdentifier.h"
#include "pxr/imaging/hdSt/textureIdentifier.h"
#include "pxr/imaging/hdSt/textureObject.h"
#include "pxr/imaging/hdSt/textureObjectRegistry.h"
#include "pxr/imaging/hdSt/unitTestGLDrawing.h"
#include "pxr/imaging/hdSt/unitTestHelper.h"

#include "pxr/imaging/hd/driver.h"
#include "pxr/imaging/hd/renderIndex.h"
#include "pxr/imaging/hgi/hgi.h"
#include "pxr/imaging/hgi/texture.h"
#include "pxr/imaging/hgi/tokens.h"

#include "pxr/base/tf/errorMark.h"
#include "pxr/base/vt/value.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <set>
#include <string>
#include <vector>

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

void
_CheckPixel(
    const std::vector<uint8_t> &pixels,
    uint32_t width,
    uint32_t x,
    uint32_t y,
    uint8_t r,
    uint8_t g,
    uint8_t b,
    const char * const message)
{
    const size_t i = (size_t(y) * width + x) * 4u;
    _Check(i + 3 < pixels.size(), message);
    _Check(
        pixels[i + 0] == r && pixels[i + 1] == g &&
            pixels[i + 2] == b && pixels[i + 3] == 255,
        message);
}

void
_TestTimecodeFormatting()
{
    _Check(HdStProcTextureFormatTimecode(0.0, 24.0) ==
               "00:00:00:00",
           "timecode at zero");
    _Check(HdStProcTextureFormatTimecode(0.5, 24.0) ==
               "00:00:00:12",
           "timecode at half second 24fps");
    _Check(HdStProcTextureFormatTimecode(1.5, 24.0) ==
               "00:00:01:12",
           "timecode at 1.5 seconds 24fps");
    _Check(HdStProcTextureFormatTimecode(3661.25, 24.0) ==
               "01:01:01:06",
           "timecode hours/minutes/seconds/frames");
    _Check(HdStProcTextureFormatTimecode(-5.0, 24.0) ==
               "00:00:00:00",
           "negative timecode clamps to zero");

    uint64_t frame = 999;
    const std::string text =
        HdStProcTextureFormatTimecode(0.5, 24.0, &frame);
    _Check(text == "00:00:00:12" && frame == 12,
           "timecode frame output");
}

void
_TestRenderSmpteBars()
{
    HdStProcTextureParams params;
    params.width = 280;
    params.height = 158;
    params.scale = 2;
    params.padding = 4;

    uint32_t width = 0;
    uint32_t height = 0;
    std::string text;
    uint64_t frame = 0;
    std::vector<uint8_t> pixels = HdStProcTextureRenderRgba(
        params, 0.5, &width, &height, &text, &frame);
    _Check(width == 280 && height == 158,
           "rendered SMPTE dimensions");
    _Check(pixels.size() == size_t(width) * height * 4u,
           "rendered SMPTE byte size");
    _Check(text == "00:00:00:12" && frame == 12,
           "rendered SMPTE timecode");

    const uint32_t topY = height / 4u;
    const uint32_t barWidth = width / 7u;
    _CheckPixel(pixels, width, barWidth / 2, topY,
                191, 191, 191, "top gray bar");
    _CheckPixel(pixels, width, barWidth + barWidth / 2, topY,
                191, 191, 0, "top yellow bar");
    _CheckPixel(pixels, width, 2 * barWidth + barWidth / 2, topY,
                0, 191, 191, "top cyan bar");
    _CheckPixel(pixels, width, 3 * barWidth + barWidth / 2, topY,
                0, 191, 0, "top green bar");
    _CheckPixel(pixels, width, 4 * barWidth + barWidth / 2, topY,
                191, 0, 191, "top magenta bar");
    _CheckPixel(pixels, width, 5 * barWidth + barWidth / 2, topY,
                191, 0, 0, "top red bar");
    _CheckPixel(pixels, width, 6 * barWidth + barWidth / 2, topY,
                0, 0, 191, "top blue bar");

    const uint32_t bottomY = height - 2u;
    _CheckPixel(pixels, width, barWidth / 2, bottomY,
                0, 0, 191, "bottom blue bar");
    _CheckPixel(pixels, width, barWidth + barWidth / 2, bottomY,
                0, 0, 0, "bottom black bar");
    _CheckPixel(pixels, width, 6 * barWidth + barWidth / 2, bottomY,
                191, 191, 191, "bottom gray bar");

    // The timecode overlay must add white glyph pixels and change with time.
    bool hasWhitePixel = false;
    for (size_t i = 0; i + 3 < pixels.size(); i += 4u) {
        if (pixels[i] == 255 && pixels[i + 1] == 255 &&
            pixels[i + 2] == 255) {
            hasWhitePixel = true;
            break;
        }
    }
    _Check(hasWhitePixel, "timecode overlay glyph pixels");

    std::vector<uint8_t> samePixels = HdStProcTextureRenderRgba(
        params, 0.5);
    _Check(samePixels == pixels, "deterministic SMPTE rendering");

    std::vector<uint8_t> nextPixels = HdStProcTextureRenderRgba(
        params, 1.0 / 24.0);
    _Check(nextPixels != pixels,
           "SMPTE rendering changes with timecode frame");

    params.showTimecode = false;
    std::vector<uint8_t> noOverlayPixels =
        HdStProcTextureRenderRgba(params, 0.5);
    _Check(noOverlayPixels != pixels,
           "disabling timecode removes overlay");
    _CheckPixel(noOverlayPixels, width, width / 2, height - 4u,
                0, 0, 0, "bottom center bar without overlay");
}

void
_TestResolverAndDynamicTexture(HdStResourceRegistry * const registry)
{
    double fakeTime = 0.0;
    auto resolver = HdStCreateProcTextureResolver(
        [&fakeTime]() { return fakeTime; });
    _Check(bool(resolver), "create procedural texture resolver");

    HdStTextureIdentifier stockId;
    const VtValue emptyFallback;
    _Check(!resolver->ResolveTextureIdentifier(
               "stockTexture.png", emptyFallback, &stockId),
           "procedural resolver declines stock texture path");
    _Check(!resolver->ResolveTextureIdentifier(
               "proc-smpte://bars?width=0", emptyFallback, &stockId),
           "procedural resolver declines invalid parameters");

    HdStTextureIdentifier textureId;
    _Check(resolver->ResolveTextureIdentifier(
               "proc-smpte://bars?fps=24&width=64&height=36&scale=1&padding=2",
               emptyFallback, &textureId),
           "procedural resolver claims SMPTE path");
    _Check(textureId.GetFilePath() ==
               TfToken("proc-smpte://bars?fps=24&width=64&height=36"
                       "&scale=1&padding=2"),
           "procedural texture identifier keeps path");
    const auto *subId =
        dynamic_cast<const HdStDynamicUvSubtextureIdentifier *>(
            textureId.GetSubtextureIdentifier());
    _Check(subId != nullptr && subId->GetTextureImplementation() != nullptr,
           "procedural identifier carries dynamic implementation");

    HdSt_TextureObjectRegistry textureRegistry(registry);
    HdStTextureObjectSharedPtr object = textureRegistry.AllocateTextureObject(
        textureId, HdStTextureType::Uv);
    _Check(bool(object), "allocate procedural dynamic texture");
    auto * const dynamicObject =
        dynamic_cast<HdStDynamicUvTextureObject *>(object.get());
    _Check(dynamicObject != nullptr,
           "procedural texture allocates dynamic UV object");

    resolver->PrepareFrame();
    std::set<HdStTextureObjectSharedPtr> committed = textureRegistry.Commit();
    _Check(committed.count(object) == 1,
           "procedural texture first commit");
    _Check(bool(dynamicObject->GetTexture()) && dynamicObject->IsValid(),
           "procedural texture creates Hgi texture");
    _Check(
        dynamicObject->GetTexture()->GetDescriptor().dimensions ==
            GfVec3i(64, 36, 1),
        "procedural texture Hgi dimensions");

    // Same time: PollForUpdate returns false and no reload happens.
    resolver->PrepareFrame();
    committed = textureRegistry.Commit();
    _Check(committed.empty(),
           "unchanged timecode frame must not recommit");

    // Advance fake time by one frame: PollForUpdate returns true.
    fakeTime = 1.0 / 24.0;
    resolver->PrepareFrame();
    committed = textureRegistry.Commit();
    _Check(committed.count(object) == 1,
           "new timecode frame must recommit");
    _Check(bool(dynamicObject->GetTexture()) && dynamicObject->IsValid(),
           "procedural texture stays valid after update");

    committed.clear();
    object.reset();
    textureRegistry.GarbageCollect();

    // Fixed `time` parameter is deterministic and never polls dirty.
    HdStTextureIdentifier fixedId;
    _Check(resolver->ResolveTextureIdentifier(
               "proc-smpte://bars?fps=24&width=32&height=18&scale=1"
               "&padding=0&time=1.5",
               emptyFallback, &fixedId),
           "procedural resolver claims fixed-time path");
    HdStTextureObjectSharedPtr fixedObject =
        textureRegistry.AllocateTextureObject(fixedId, HdStTextureType::Uv);
    _Check(bool(fixedObject), "allocate fixed-time texture");
    fakeTime = 2.0;
    resolver->PrepareFrame();
    committed = textureRegistry.Commit();
    _Check(committed.count(fixedObject) == 1,
           "fixed-time texture first commit");
    fakeTime = 3.0;
    resolver->PrepareFrame();
    committed = textureRegistry.Commit();
    _Check(committed.empty(),
           "fixed-time texture does not update with clock");

    // Destroy remaining dynamic object and clean up.
    fixedObject.reset();
    textureRegistry.GarbageCollect();
}

void
_TestDefaultResolverInstalledByRenderDelegate()
{
    std::unique_ptr<Hgi> hgi = Hgi::CreatePlatformDefaultHgi();
    _Check(bool(hgi), "create Hgi for default resolver test");

    {
        HdStResourceRegistry directRegistry(hgi.get());
        _Check(directRegistry.GetDynamicTextureResolver() == nullptr,
               "direct resource registry defaults to no resolver");
    }

    HdDriver hgiDriver{
        HgiTokens->renderDriver,
        VtValue(hgi.get())};
    HdStRenderDelegate renderDelegate;
    std::unique_ptr<HdRenderIndex> renderIndex(
        HdRenderIndex::New(&renderDelegate, {&hgiDriver}));
    _Check(bool(renderIndex),
           "create render index for default resolver test");

    auto registry = std::static_pointer_cast<HdStResourceRegistry>(
        renderIndex->GetResourceRegistry());
    _Check(bool(registry),
           "get resource registry for default resolver test");
    HdStDynamicTextureResolver * const resolver =
        registry->GetDynamicTextureResolver();
    _Check(resolver != nullptr,
           "HdStRenderDelegate installs default procedural resolver");

    HdStTextureIdentifier id;
    const VtValue fallback;
    _Check(resolver->ResolveTextureIdentifier(
               "proc-smpte://bars?fps=24&width=64&height=36&time=0",
               fallback, &id),
           "default resolver claims proc-smpte path");
    _Check(!resolver->ResolveTextureIdentifier(
               "stockTexture.png", fallback, &id),
           "default resolver declines stock texture path");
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
        _TestTimecodeFormatting();
        _TestRenderSmpteBars();
        _TestResolverAndDynamicTexture(
            _driver->GetResourceRegistry().get());
        _TestDefaultResolverInstalledByRenderDelegate();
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
