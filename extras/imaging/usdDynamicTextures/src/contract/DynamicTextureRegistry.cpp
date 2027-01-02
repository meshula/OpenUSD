//
// Copyright 2026
//
// Session-scoped provider registry implementation for the dynamic texture
// contract scaffold.
#include "usdDynamicTextures/DynamicTextureSource.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE
namespace UsdDynamicTextures {

namespace {

class SessionDynamicTextureRegistry final : public DynamicTextureRegistry
{
public:
    void RegisterProvider(std::shared_ptr<SourceProvider> provider) override
    {
        if (!provider) {
            return;
        }
        const std::string name = provider->GetProviderName();
        // Replace an existing provider of the same name in place; otherwise
        // append. Last-registered provider wins during resolution.
        for (auto &entry : _providers) {
            if (entry.first == name) {
                entry.second = std::move(provider);
                return;
            }
        }
        _providers.emplace_back(name, std::move(provider));
    }

    void UnregisterProvider(const std::string &providerName) override
    {
        for (auto it = _providers.begin(); it != _providers.end(); ++it) {
            if (it->first == providerName) {
                _providers.erase(it);
                return;
            }
        }
    }

    void Clear() override { _providers.clear(); }

    std::shared_ptr<DynamicTextureSource> ResolveSource(
        const SourceOpenRequest &request,
        Diagnostic *diagnostic) override
    {
        if (diagnostic) {
            *diagnostic = Diagnostic();
        }
        if (request.key.provider.empty() && request.location.empty()) {
            if (diagnostic) {
                diagnostic->code = DiagnosticCodes::SourceMissing;
                diagnostic->message =
                    "SourceOpenRequest has neither provider key nor location";
            }
            return nullptr;
        }

        // Last registered provider has first refusal (matches OpenUSD plugin
        // precedence convention).
        for (auto it = _providers.rbegin(); it != _providers.rend(); ++it) {
            const std::shared_ptr<SourceProvider> &provider = it->second;
            if (!provider || !provider->CanResolve(request)) {
                continue;
            }
            Diagnostic providerDiagnostic;
            std::shared_ptr<DynamicTextureSource> source =
                provider->OpenSource(request, &providerDiagnostic);
            if (source) {
                return source;
            }
            if (diagnostic) {
                if (providerDiagnostic.IsValid()) {
                    *diagnostic = providerDiagnostic;
                } else {
                    diagnostic->code = DiagnosticCodes::SourceOpenFailed;
                    diagnostic->message =
                        "Provider '" + it->first + "' claimed source but failed to open it";
                }
            }
            return nullptr;
        }

        if (diagnostic) {
            diagnostic->code = DiagnosticCodes::SourceMissing;
            diagnostic->message =
                "No provider registered for source '" + request.key.ToString() + "'";
        }
        return nullptr;
    }

private:
    std::vector<std::pair<std::string, std::shared_ptr<SourceProvider>>> _providers;
};

} // namespace

std::unique_ptr<DynamicTextureRegistry> CreateDynamicTextureRegistry()
{
    return std::make_unique<SessionDynamicTextureRegistry>();
}

} // namespace UsdDynamicTextures
PXR_NAMESPACE_CLOSE_SCOPE
