//
// Copyright 2026
//
// Compile/behavior smoke test for the dynamic texture contract headers.
// Verifies header self-containment and basic value semantics without linking
// hdSt or touching renderer state.
#include "usdDynamicTextures/DynamicTextureContract.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <utility>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace UsdDynamicTextures;

namespace {

class TestLeaseToken final : public LeaseReleaseToken
{
public:
    explicit TestLeaseToken(int *counter) : _counter(counter) {}
    void Release() noexcept override
    {
        if (_counter) {
            ++(*_counter);
        }
    }
private:
    int *_counter = nullptr;
};

int Fail(const char *message)
{
    std::fprintf(stderr, "contract header smoke: %s\n", message);
    return 1;
}

} // namespace

int main()
{
    // Time/range helpers.
    TimeBase tb;
    if (!tb.IsValid() || std::fabs(tb.ToSeconds(24.0) - 24.0) > 1e-12) {
        return Fail("TimeBase conversion");
    }
    MediaRange span;
    span.start = 0.0;
    span.end = 48.0;
    if (!span.Contains(24.0) || span.Contains(49.0) || span.IsEmpty()) {
        return Fail("MediaRange containment");
    }

    // Hints and capabilities.
    TimingHints hints;
    hints.latency.minSeconds = 0.01;
    hints.latency.typicalSeconds = 0.05;
    hints.latency.maxSeconds = 0.1;
    hints.preroll.frames = 4;
    if (!hints.latency.IsValid() ||
        std::fabs(hints.GetRequestLeadSeconds() - 0.1) > 1e-12) {
        return Fail("latency hint");
    }
    if (std::fabs(hints.GetPrerollLeadSeconds(24.0) - (4.0 / 24.0)) > 1e-12) {
        return Fail("preroll hint");
    }

    SourceCapabilities caps;
    caps.kind = SourceKind::FileVideo;
    caps.seekable = true;
    caps.deterministic = true;
    caps.timeBase = tb;
    caps.nominalFrameRate = 24.0;
    caps.planes = PlaneRole::Color | PlaneRole::Alpha;
    if (!caps.HasPlane(PlaneRole::Color) ||
        !caps.HasPlane(PlaneRole::Alpha) ||
        caps.HasPlane(PlaneRole::Depth)) {
        return Fail("plane mask");
    }

    // Descriptor/payload/lease lifetime.
    PlaneDescriptor desc;
    desc.role = PlaneRole::Color;
    desc.format.layout = PlaneLayout::FourChannel;
    desc.format.dataType = PlaneDataType::UNorm8;
    desc.format.channelCount = 4;
    desc.format.bitDepth = 8;
    desc.format.colorSpace = ColorSpace::sRGB;
    desc.dimensions = GfVec2i(640, 360);

    CpuTexturePayload cpu;
    static const uint8_t pixels[4 * 4 * 4] = {};
    cpu.owner = std::make_shared<int>(1);
    cpu.data = pixels;
    cpu.byteSize = sizeof(pixels);
    cpu.rowStrideBytes = 4 * 4;

    PlanePayload payload;
    payload.descriptor = desc;
    payload.data = cpu;
    payload.completion.kind = CompletionKind::Immediate;
    if (!payload.IsValid() || !payload.IsCpu() || payload.IsGpu()) {
        return Fail("CPU plane payload");
    }

    int releases = 0;
    FrameLease lease;
    lease.sourceKey = SourceKey{ "video", "shot.mov", "hero" };
    lease.frameTime = 24.0;
    lease.validRange = span;
    lease.generation = 7;
    lease.planes.push_back(payload);
    lease.releaseToken = std::make_shared<TestLeaseToken>(&releases);
    if (!lease.IsValid() || !lease.HasPlane(PlaneRole::Color) ||
        lease.FindPlane(PlaneRole::Color) == nullptr) {
        return Fail("frame lease validity");
    }
    {
        FrameLease moved = std::move(lease);
        if (!moved.IsValid() || lease.IsValid()) {
            return Fail("frame lease move");
        }
        moved.Release();
        moved.Release();
    }
    if (releases != 1) {
        return Fail("lease release idempotence");
    }

    // SourceKey per-use identity.
    if (SourceKey{ "video", "clip.mov", "useA" } ==
        SourceKey{ "video", "clip.mov", "useB" }) {
        return Fail("SourceKey use identity");
    }

    // Readiness helper semantics.
    Readiness ready;
    ready.state = ReadinessState::Ready;
    ready.frameTime = 24.0;
    ready.validRange = span;
    ready.generation = 7;
    if (!ready.HasUsableFrame() || !ready.IsReady()) {
        return Fail("readiness ready");
    }
    Readiness stale = ready;
    stale.state = ReadinessState::Stale;
    if (!stale.HasUsableFrame() || stale.IsReady()) {
        return Fail("readiness stale");
    }

    std::printf("contract header smoke: OK (ABI %u)\n", ContractABI);
    return 0;
}
