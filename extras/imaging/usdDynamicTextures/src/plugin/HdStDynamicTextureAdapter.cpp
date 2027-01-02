//
// Copyright 2026
//
// hdSt integration bridge for the dynamic texture contract: resolver,
// custom dynamic subtexture identifier, and HdStDynamicUvTextureImplementation
// backed by the contract scheduler. CPU image payload path is implemented;
// native zero-copy/texture import attaches in the video/backend task.
#include "usdDynamicTextures/HdStSession.h"

#include "pxr/imaging/hdSt/dynamicUvTextureImplementation.h"
#include "pxr/imaging/hdSt/dynamicUvTextureObject.h"
#include "pxr/imaging/hdSt/subtextureIdentifier.h"
#include "pxr/imaging/hdSt/textureCpuData.h"
#include "pxr/imaging/hdSt/textureIdentifier.h"

#include "pxr/imaging/hgi/texture.h"
#include "pxr/imaging/hgi/types.h"
#include "pxr/imaging/hd/enums.h"

#include "HdStVideoTextureBridge.h"

#include "pxr/base/gf/vec2i.h"
#include "pxr/base/gf/vec3i.h"
#include "pxr/base/tf/diagnostic.h"
#include "pxr/base/tf/hash.h"
#include "pxr/base/tf/token.h"

#include "pxr/base/vt/value.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

namespace {

struct Binding;
struct SessionState;

// ---------------------------------------------------------------------------
// Parsing helpers for file-path source keys:
//   proc-timecode://clock?fps=24&scale=2&width=96&height=12
//   proc-pattern://checker?mode=checker
// ---------------------------------------------------------------------------

std::string UrlDecode(const std::string &value)
{
    std::string out;
    out.reserve(value.size());
    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '%' && i + 2 < value.size()) {
            auto hexVal = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return 10 + c - 'a';
                if (c >= 'A' && c <= 'F') return 10 + c - 'A';
                return -1;
            };
            const int hi = hexVal(value[i + 1]);
            const int lo = hexVal(value[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(char((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(value[i]);
    }
    return out;
}

bool TryParseDouble(const std::string &s, double *out)
{
    if (s.empty()) {
        return false;
    }
    char *end = nullptr;
    const double value = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || !end || *end != '\0') {
        return false;
    }
    *out = value;
    return true;
}

void ParseQueryParameters(const std::string &query, SourceOpenRequest *request)
{
    size_t pos = 0;
    while (pos < query.size()) {
        size_t amp = query.find('&', pos);
        if (amp == std::string::npos) {
            amp = query.size();
        }
        const std::string pair = query.substr(pos, amp - pos);
        pos = amp + 1;
        if (pair.empty()) {
            continue;
        }
        const size_t eq = pair.find('=');
        const std::string rawKey = eq == std::string::npos
            ? pair : pair.substr(0, eq);
        const std::string rawVal = eq == std::string::npos
            ? std::string() : pair.substr(eq + 1);
        const std::string key = UrlDecode(rawKey);
        const std::string val = UrlDecode(rawVal);
        if (key.empty()) {
            continue;
        }
        double number = 0.0;
        if (TryParseDouble(val, &number)) {
            request->parameters[key] = VtValue(number);
        } else if (val == "true" || val == "false") {
            request->parameters[key] = VtValue(val == "true");
        } else {
            request->parameters[key] = VtValue(val);
        }
    }
}

bool ParseSourceFile(const std::string &filePath, SourceOpenRequest *request)
{
    if (!request || filePath.empty()) {
        return false;
    }
    *request = SourceOpenRequest();
    request->location = filePath;

    std::string remainder = filePath;
    std::string provider;
    const size_t schemeSep = remainder.find("://");
    if (schemeSep != std::string::npos) {
        provider = remainder.substr(0, schemeSep);
        remainder = remainder.substr(schemeSep + 3);
    } else {
        const size_t colon = remainder.find(':');
        const size_t slash = remainder.find('/');
        if (colon != std::string::npos && colon > 0 &&
            (slash == std::string::npos || colon < slash)) {
            provider = remainder.substr(0, colon);
            remainder = remainder.substr(colon + 1);
        }
    }

    std::string query;
    const size_t qpos = remainder.find('?');
    if (qpos != std::string::npos) {
        query = remainder.substr(qpos + 1);
        remainder = remainder.substr(0, qpos);
    }

    request->key.provider = provider;
    request->key.resource = remainder.empty() ? filePath : remainder;
    request->key.useId.clear();
    if (!query.empty()) {
        ParseQueryParameters(query, request);
    }
    return true;
}

// ---------------------------------------------------------------------------
// CPU HdStTextureCpuData wrapper for a contract CpuTexturePayload
// ---------------------------------------------------------------------------

class DynamicCpuTextureData final : public HdStTextureCpuData
{
public:
    DynamicCpuTextureData(
        const CpuTexturePayload &payload,
        const HgiTextureDesc &desc,
        bool flipVertically)
        : _owner(payload.owner)
        , _desc(desc)
    {
        _desc.initialData = payload.data;
        _desc.pixelsByteSize = payload.byteSize;

        // Hgi's CPU upload treats the first row as the bottom of the
        // texture; contract CPU payloads authored top-left need a row flip
        // before upload so Storm samples them upright.
        const int width = desc.dimensions[0];
        const int height = desc.dimensions[1];
        if (flipVertically && desc.format == HgiFormatUNorm8Vec4 &&
            width > 0 && height > 0 &&
            payload.rowStrideBytes == size_t(width) * 4u &&
            payload.byteSize == size_t(width) * size_t(height) * 4u) {
            _flippedPixels.resize(payload.byteSize);
            const size_t rowBytes = size_t(width) * 4u;
            for (int y = 0; y < height; ++y) {
                std::memcpy(
                    _flippedPixels.data() + size_t(y) * rowBytes,
                    payload.data +
                        size_t(height - 1 - y) * rowBytes,
                    rowBytes);
            }
            _desc.initialData = _flippedPixels.data();
        }
    }

    const HgiTextureDesc &GetTextureDesc() const override { return _desc; }
    bool GetGenerateMipmaps() const override { return false; }
    bool IsValid() const override
    {
        return _desc.initialData != nullptr && _desc.pixelsByteSize > 0;
    }

private:
    std::shared_ptr<const void> _owner;
    std::vector<uint8_t> _flippedPixels;
    HgiTextureDesc _desc;
};

bool ToHgiFormat(const PlaneFormat &format, HgiFormat *outFormat)
{
    if (!outFormat) {
        return false;
    }
    switch (format.dataType) {
        case PlaneDataType::UNorm8:
            switch (format.layout) {
                case PlaneLayout::SingleChannel:
                    *outFormat = HgiFormatUNorm8;
                    return true;
                case PlaneLayout::TwoChannel:
                    *outFormat = HgiFormatUNorm8Vec2;
                    return true;
                case PlaneLayout::FourChannel:
                    *outFormat = HgiFormatUNorm8Vec4;
                    return true;
                default:
                    return false;
            }
        case PlaneDataType::Float16:
            if (format.layout == PlaneLayout::FourChannel) {
                *outFormat = HgiFormatFloat16Vec4;
                return true;
            }
            return false;
        case PlaneDataType::Float32:
            if (format.layout == PlaneLayout::FourChannel) {
                *outFormat = HgiFormatFloat32Vec4;
                return true;
            }
            return false;
        default:
            return false;
    }
}

bool BuildHgiTextureDesc(
    const PlaneDescriptor &planeDesc,
    HgiTextureDesc *outDesc)
{
    if (!outDesc || !planeDesc.IsValid()) {
        return false;
    }
    HgiFormat format = HgiFormatInvalid;
    if (!ToHgiFormat(planeDesc.format, &format)) {
        return false;
    }
    HgiTextureDesc desc;
    desc.debugName = "HdDynamicTexture";
    desc.usage = HgiTextureUsageBitsShaderRead;
    desc.format = format;
    desc.type = HgiTextureType2D;
    desc.dimensions = GfVec3i(
        planeDesc.dimensions[0], planeDesc.dimensions[1], 1);
    desc.layerCount = 1;
    desc.mipLevels = 1;
    desc.sampleCount = HgiSampleCount1;
    *outDesc = desc;
    return true;
}

HgiTextureDesc MakeFallbackDesc()
{
    static const uint8_t black[4] = { 0, 0, 0, 255 };
    HgiTextureDesc desc;
    desc.debugName = "HdDynamicTextureFallback";
    desc.usage = HgiTextureUsageBitsShaderRead;
    desc.format = HgiFormatUNorm8Vec4;
    desc.type = HgiTextureType2D;
    desc.dimensions = GfVec3i(1, 1, 1);
    desc.layerCount = 1;
    desc.mipLevels = 1;
    desc.sampleCount = HgiSampleCount1;
    desc.pixelsByteSize = sizeof(black);
    desc.initialData = black;
    return desc;
}


// ---------------------------------------------------------------------------
// Binding/session state
// ---------------------------------------------------------------------------

struct Binding
{
    std::weak_ptr<SessionState> session;
    std::string filePath;
    SourceKey key;
    std::shared_ptr<DynamicTextureSource> source;
    ConsumerHandleId handle = 0;

    std::mutex mutex;
    std::shared_ptr<FrameLease> stagedLease;
    bool stagedFallback = false;
    bool stagedHasUpdate = false;
    uint64_t stagedGeneration = 0;
    std::shared_ptr<FrameLease> committedLease;
    uint64_t committedGeneration = 0;
    bool fallbackVisible = false;
};

struct SessionState : std::enable_shared_from_this<SessionState>
{
    std::shared_ptr<DynamicTextureRegistry> registry;
    std::unique_ptr<DynamicTextureScheduler> scheduler;
    std::shared_ptr<HdStDynamicTextureResolver> resolver;

    mutable std::mutex contextMutex;
    FrameContext context;

    mutable std::mutex bindingsMutex;
    std::map<std::string, std::shared_ptr<Binding>> bindings;

    void RemoveBinding(const std::shared_ptr<Binding> &binding)
    {
        std::lock_guard<std::mutex> lock(bindingsMutex);
        for (auto it = bindings.begin(); it != bindings.end(); ++it) {
            if (it->second == binding) {
                bindings.erase(it);
                return;
            }
        }
    }
};

// ---------------------------------------------------------------------------
// Dynamic subtexture identifier + implementation
// ---------------------------------------------------------------------------

class HdDynamicTextureSubtextureIdentifier;
HdStDynamicUvTextureImplementation *GetDynamicTextureImplementation();

class HdDynamicTextureSubtextureIdentifier final
    : public HdStDynamicUvSubtextureIdentifier
{
public:
    explicit HdDynamicTextureSubtextureIdentifier(
        std::shared_ptr<Binding> binding)
        : _binding(std::move(binding))
    {
    }

    std::unique_ptr<HdStSubtextureIdentifier> Clone() const override
    {
        return std::make_unique<HdDynamicTextureSubtextureIdentifier>(_binding);
    }

    HdStDynamicUvTextureImplementation *GetTextureImplementation() const override
    {
        return GetDynamicTextureImplementation();
    }

    const std::shared_ptr<Binding> &GetBinding() const { return _binding; }

protected:
    ID _Hash() const override
    {
        const uintptr_t ptr = reinterpret_cast<uintptr_t>(_binding.get());
        return TfHash::Combine(
            TfToken("HdDynamicTextureSubtextureIdentifier"),
            ptr,
            _binding ? _binding->filePath : std::string());
    }

private:
    std::shared_ptr<Binding> _binding;
};

std::shared_ptr<Binding> GetBindingFromObject(
    const HdStDynamicUvTextureObject *textureObject)
{
    if (!textureObject) {
        return nullptr;
    }
    const auto *subId = dynamic_cast<const HdDynamicTextureSubtextureIdentifier *>(
        textureObject->GetTextureIdentifier().GetSubtextureIdentifier());
    return subId ? subId->GetBinding() : nullptr;
}

class HdDynamicTextureImplementation final
    : public HdStDynamicUvTextureImplementation
{
public:
    bool PollForUpdate(HdStDynamicUvTextureObject *textureObject) override
    {
        auto binding = GetBindingFromObject(textureObject);
        if (!binding) {
            return false;
        }
        auto state = binding->session.lock();
        if (!state || !state->scheduler) {
            return false;
        }
        ConsumerHandleId handle = 0;
        {
            std::lock_guard<std::mutex> lock(binding->mutex);
            handle = binding->handle;
        }
        if (handle == 0) {
            return false;
        }

        CommitDecision decision = state->scheduler->TryCommit(handle);
        std::lock_guard<std::mutex> lock(binding->mutex);
        if (decision.action == CommitAction::BindNewLease && decision.lease) {
            binding->stagedLease = decision.lease;
            binding->stagedFallback = false;
            binding->stagedHasUpdate = true;
            binding->stagedGeneration = decision.generation;
            return true;
        }
        if (decision.action == CommitAction::ShowFallback ||
            decision.action == CommitAction::Failed) {
            binding->stagedLease.reset();
            binding->stagedFallback = true;
            binding->stagedHasUpdate = true;
            binding->stagedGeneration = 0;
            return true;
        }
        return false;
    }

    void Load(HdStDynamicUvTextureObject *textureObject) override
    {
        auto binding = GetBindingFromObject(textureObject);
        if (!binding) {
            return;
        }
        std::shared_ptr<FrameLease> lease;
        bool fallback = false;
        {
            std::lock_guard<std::mutex> lock(binding->mutex);
            lease = binding->stagedLease;
            fallback = binding->stagedFallback;
        }
        textureObject->SetCpuData(nullptr);
        if (fallback || !lease || !lease->IsValid()) {
            return;
        }
        const PlanePayload *plane = lease->FindPlane(PlaneRole::Color);
        if (!plane || !plane->IsCpu()) {
            // GPU zero-copy payload import is owned by the backend/video task.
            return;
        }
        const CpuTexturePayload *cpu =
            std::get_if<CpuTexturePayload>(&plane->data);
        if (!cpu || !cpu->IsValid()) {
            return;
        }
        HgiTextureDesc desc;
        if (!BuildHgiTextureDesc(plane->descriptor, &desc)) {
            return;
        }
        auto cpuData = std::make_unique<DynamicCpuTextureData>(
            *cpu, desc,
            plane->descriptor.format.origin == TextureOrigin::TopLeft);
        textureObject->SetCpuData(std::move(cpuData));
    }

    void Commit(HdStDynamicUvTextureObject *textureObject) override
    {
        auto binding = GetBindingFromObject(textureObject);
        if (!binding) {
            return;
        }
        std::shared_ptr<FrameLease> lease;
        bool fallback = false;
        uint64_t generation = 0;
        {
            std::lock_guard<std::mutex> lock(binding->mutex);
            lease = binding->stagedLease;
            fallback = binding->stagedFallback;
            generation = binding->stagedGeneration;
        }

        textureObject->DestroyTexture();

        bool created = false;
        if (!fallback && lease && lease->IsValid()) {
            const PlanePayload *plane =
                lease->FindPlane(PlaneRole::Color);
            if (plane && plane->IsGpu()) {
#if defined(__APPLE__) && defined(PXR_METAL_SUPPORT_ENABLED)
                created = HdStCommitGpuVideoLease(textureObject, *plane);
#endif
            } else if (HdStTextureCpuData *cpu =
                           textureObject->GetCpuData()) {
                if (cpu->IsValid()) {
                    textureObject->CreateTexture(cpu->GetTextureDesc());
                    if (cpu->GetGenerateMipmaps()) {
                        textureObject->GenerateMipmaps();
                    }
                    created = true;
                }
            }
        }
        textureObject->SetCpuData(nullptr);

        if (fallback || !created) {
            textureObject->CreateTexture(MakeFallbackDesc());
        }

        ConsumerHandleId handle = 0;
        std::shared_ptr<SessionState> state = binding->session.lock();
        {
            std::lock_guard<std::mutex> lock(binding->mutex);
            if (created && !fallback) {
                binding->committedLease = lease;
                binding->committedGeneration = generation;
                binding->fallbackVisible = false;
            } else {
                binding->committedLease.reset();
                binding->committedGeneration = 0;
                binding->fallbackVisible = true;
            }
            binding->stagedLease.reset();
            binding->stagedFallback = false;
            binding->stagedHasUpdate = false;
            binding->stagedGeneration = 0;
            handle = binding->handle;
        }
        if (state && state->scheduler && handle != 0) {
            // CPU uploads and the prototype GPU YCbCr conversion submit with
            // WaitUntilCompleted before reaching here, so the previous lease
            // GPU work is complete and can be retired.
            state->scheduler->NotifyLeaseComplete(handle);
        }
    }

    bool IsValid(const HdStDynamicUvTextureObject *textureObject) override
    {
        return textureObject && static_cast<bool>(textureObject->GetTexture());
    }

    void OnTextureObjectDestroyed(HdStDynamicUvTextureObject *textureObject) override
    {
        auto binding = GetBindingFromObject(textureObject);
        if (!binding) {
            return;
        }
        ConsumerHandleId handle = 0;
        {
            std::lock_guard<std::mutex> lock(binding->mutex);
            handle = binding->handle;
            binding->handle = 0;
            binding->stagedLease.reset();
            binding->committedLease.reset();
        }
        if (auto state = binding->session.lock()) {
            if (state->scheduler && handle != 0) {
                state->scheduler->UnregisterConsumer(handle);
            }
            state->RemoveBinding(binding);
        }
    }
};

HdStDynamicUvTextureImplementation *GetDynamicTextureImplementation()
{
    static HdDynamicTextureImplementation implementation;
    return &implementation;
}

// ---------------------------------------------------------------------------
// Resolver adapter
// ---------------------------------------------------------------------------

class HdDynamicTextureResolverAdapter final : public HdStDynamicTextureResolver
{
public:
    explicit HdDynamicTextureResolverAdapter(std::weak_ptr<SessionState> state)
        : _state(std::move(state))
    {
    }

    void PrepareFrame() override
    {
        auto state = _state.lock();
        if (!state || !state->scheduler) {
            return;
        }
        FrameContext context;
        {
            std::lock_guard<std::mutex> lock(state->contextMutex);
            context = state->context;
        }
        state->scheduler->PrepareFrame(context);
    }

    bool ResolveTextureIdentifier(
        const std::string &filePath,
        const VtValue &fallback,
        HdStTextureIdentifier *outIdentifier) override
    {
        auto state = _state.lock();
        if (!state || !state->scheduler || !state->registry || !outIdentifier) {
            return false;
        }
        SourceOpenRequest request;
        if (!ParseSourceFile(filePath, &request)) {
            return false;
        }

        std::shared_ptr<Binding> binding;
        {
            std::lock_guard<std::mutex> lock(state->bindingsMutex);
            auto it = state->bindings.find(filePath);
            if (it != state->bindings.end()) {
                binding = it->second;
            }
        }

        if (!binding) {
            Diagnostic diagnostic;
            std::shared_ptr<DynamicTextureSource> source =
                state->registry->ResolveSource(request, &diagnostic);
            if (!source) {
                // A provider claimed the source but failed to open it (e.g.
                // a legacy video asset path pointing at a missing/corrupt
                // movie). Surface the diagnostic instead of silently falling
                // back to static image loading. SourceMissing simply means no
                // dynamic provider recognized a stock static asset path.
                if (diagnostic.code != DiagnosticCodes::SourceMissing &&
                    !diagnostic.message.empty()) {
                    TF_WARN("Dynamic texture resolver could not resolve '%s' "
                            "(%s): %s",
                            filePath.c_str(), diagnostic.code.c_str(),
                            diagnostic.message.c_str());
                }
                return false;
            }
            const ConsumerHandleId handle = state->scheduler->RegisterConsumer(
                request.key, source, PlaneMaskFromRole(PlaneRole::Color), 0);
            if (handle == 0) {
                return false;
            }
            binding = std::make_shared<Binding>();
            binding->session = state;
            binding->filePath = filePath;
            binding->key = request.key;
            binding->source = source;
            binding->handle = handle;
            std::lock_guard<std::mutex> lock(state->bindingsMutex);
            auto [it, inserted] = state->bindings.emplace(filePath, binding);
            if (!inserted && it->second) {
                // Another resolution won the race: keep existing binding and
                // undo our duplicate consumer.
                state->scheduler->UnregisterConsumer(handle);
                binding = it->second;
            }
        }

        *outIdentifier = HdStTextureIdentifier(
            TfToken(filePath),
            std::make_unique<HdDynamicTextureSubtextureIdentifier>(binding),
            fallback);
        return true;
    }

private:
    std::weak_ptr<SessionState> _state;
};

} // namespace

struct HdDynamicTextureSession::Impl
{
    std::shared_ptr<SessionState> state;
};

HdDynamicTextureSession::HdDynamicTextureSession(const SchedulerConfig &config)
    : _impl(std::make_shared<Impl>())
{
    _impl->state = std::make_shared<SessionState>();
    _impl->state->registry = std::shared_ptr<DynamicTextureRegistry>(
        CreateDynamicTextureRegistry().release());
    _impl->state->scheduler = CreateDynamicTextureScheduler(config);
    _impl->state->resolver = std::make_shared<HdDynamicTextureResolverAdapter>(
        _impl->state);
}

HdDynamicTextureSession::~HdDynamicTextureSession() = default;

DynamicTextureRegistry &HdDynamicTextureSession::GetRegistry()
{
    return *_impl->state->registry;
}

const DynamicTextureRegistry &HdDynamicTextureSession::GetRegistry() const
{
    return *_impl->state->registry;
}

DynamicTextureScheduler &HdDynamicTextureSession::GetScheduler()
{
    return *_impl->state->scheduler;
}

const DynamicTextureScheduler &HdDynamicTextureSession::GetScheduler() const
{
    return *_impl->state->scheduler;
}

void HdDynamicTextureSession::SetFrameContext(const FrameContext &context)
{
    std::lock_guard<std::mutex> lock(_impl->state->contextMutex);
    _impl->state->context = context;
}

FrameContext HdDynamicTextureSession::GetFrameContext() const
{
    std::lock_guard<std::mutex> lock(_impl->state->contextMutex);
    return _impl->state->context;
}

std::shared_ptr<HdStDynamicTextureResolver>
HdDynamicTextureSession::GetResolver() const
{
    return _impl->state->resolver;
}

std::shared_ptr<HdDynamicTextureSession> CreateHdDynamicTextureSession(
    const SchedulerConfig &config)
{
    return std::make_shared<HdDynamicTextureSession>(config);
}

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE
