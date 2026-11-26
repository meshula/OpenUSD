//
// Copyright 2026 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//

#include "pxr/pxr.h"
#include "pxr/usd/usdProfiles/profileRegistry.h"
#include "pxr/usd/usdProfiles/claimsAPI.h"
#include "pxr/usd/usdProfiles/profilesDocUtils.h"
#include "pxr/usd/usd/stage.h"
#include "pxr/usd/usd/references.h"
#include "pxr/usd/sdf/path.h"
#include "pxr/base/tf/diagnostic.h"
#include "pxr/base/tf/diagnosticTrap.h"
#include "pxr/base/tf/token.h"
#include "pxr/base/vt/array.h"
#include "pxr/base/vt/dictionary.h"

#include <cstdio>
#include <string>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE
USDPROFILES_API void Usd_ProfilesRegistryTestClear();
USDPROFILES_API bool Usd_ProfilesRegistryTestLoadFromFile(
    const std::string& filePath,
    std::vector<std::string>* errors = nullptr);
PXR_NAMESPACE_CLOSE_SCOPE

PXR_NAMESPACE_USING_DIRECTIVE

using CR = UsdProfileRegistry::CapabilityResult;
using QS = UsdProfileRegistry::QueryStatus;

static bool
_ResultContains(const std::set<CR>& v, const TfToken& t)
{
    for (const auto& r : v) {
        if (r.capability == t) return true;
    }
    return false;
}

static QS
_ResultStatus(const std::set<CR>& v, const TfToken& t)
{
    for (const auto& r : v) {
        if (r.capability == t) return r.status;
    }
    TF_AXIOM(false);
    return QS::NoPath;
}

//----------------------------------------------------------------------------
// TestIsProfile
//
// Factored from testUsdProfilesRegistry: verifies IsProfile() correctly
// reflects the "isProfile": true flag and leaves non-profile nodes false.
//----------------------------------------------------------------------------

static void
TestIsProfile()
{
    std::vector<std::string> errors;
    bool ok = Usd_ProfilesRegistryTestLoadFromFile("testIsProfile.json", &errors);
    TF_AXIOM(ok);
    TF_AXIOM(errors.empty());

    TF_AXIOM( UsdProfileRegistry::IsProfile(TfToken("usd.core.26.03")));
    TF_AXIOM( UsdProfileRegistry::IsProfile(TfToken("usd.core.26.11")));
    TF_AXIOM(!UsdProfileRegistry::IsProfile(TfToken("usd")));
    TF_AXIOM(!UsdProfileRegistry::IsProfile(TfToken("usd.geom")));
    TF_AXIOM(!UsdProfileRegistry::IsProfile(TfToken("usd.geom.mesh")));
    TF_AXIOM(!UsdProfileRegistry::IsProfile(TfToken("no.such.capability")));
    TF_AXIOM(!UsdProfileRegistry::IsProfile(TfToken()));

    // IsProfile doesn't affect normal capability queries
    TF_AXIOM(UsdProfileRegistry::HasCapability(TfToken("usd.core.26.03")));
    TF_AXIOM(UsdProfileRegistry::HasCapability(TfToken("usd.core.26.11")));
    TF_AXIOM(UsdProfileRegistry::HasPredecessor(
        TfToken("usd.core.26.03"), TfToken("usd")) == QS::ValidPath);
    // Profile supersession: 26.11 deprecates 26.03
    TF_AXIOM(UsdProfileRegistry::HasPredecessor(
        TfToken("usd.core.26.11"), TfToken("usd.core.26.03")) == QS::Deprecated);

    printf("  TestIsProfile passed\n");
}

//----------------------------------------------------------------------------
// TestDomains
//
// Verifies IsDomain(), GetAllDomains(), and the domain order rule: the longest
// chain of domain nodes from a root, minus one. Non-domain nodes such as
// usd.core don't count, and disjunct roots (yoyodyne) are allowed.
//----------------------------------------------------------------------------

static void
TestDomains()
{
    using DOV = UsdProfileRegistry::DomainOrderVector;

    std::vector<std::string> errors;
    bool ok = Usd_ProfilesRegistryTestLoadFromFile("testDomains.json", &errors);
    TF_AXIOM(ok);
    TF_AXIOM(errors.empty());

    TF_AXIOM( UsdProfileRegistry::IsDomain(TfToken("usd")));
    TF_AXIOM( UsdProfileRegistry::IsDomain(TfToken("usd.geom")));
    TF_AXIOM( UsdProfileRegistry::IsDomain(TfToken("yoyodyne")));
    TF_AXIOM( UsdProfileRegistry::IsDomain(TfToken("yoyodyne.ot.geom")));
    TF_AXIOM(!UsdProfileRegistry::IsDomain(TfToken("usd.core")));
    TF_AXIOM(!UsdProfileRegistry::IsDomain(TfToken("usd.core.colorspace")));
    TF_AXIOM(!UsdProfileRegistry::IsDomain(
        TfToken("yoyodyne.overthruster")));
    TF_AXIOM(!UsdProfileRegistry::IsDomain(TfToken("orphan")));
    TF_AXIOM(!UsdProfileRegistry::IsDomain(TfToken("no.such.capability")));
    TF_AXIOM(!UsdProfileRegistry::IsDomain(TfToken()));

    TF_AXIOM(UsdProfileRegistry::GetAllDomains() == std::set<TfToken>({
        TfToken("usd"), TfToken("usd.geom"),
        TfToken("yoyodyne"), TfToken("yoyodyne.ot.geom")}));

    TF_AXIOM(UsdProfileRegistry::GetCapabilityMetadata(TfToken("usd.geom"))
             ["isDomain"] == VtValue(true));
    TF_AXIOM(UsdProfileRegistry::GetCapabilityMetadata(TfToken("usd.core"))
             ["isDomain"] == VtValue(false));

    TF_AXIOM(UsdProfileRegistry::GetDomains(TfToken("usd.geom.mesh")) == DOV({
        {TfToken("usd"), 0}, {TfToken("usd.geom"), 1}}));

    TF_AXIOM(UsdProfileRegistry::GetDomains(TfToken("usd.core.colorspace"))
             == DOV({{TfToken("usd"), 0}}));

    TF_AXIOM(UsdProfileRegistry::GetDomains(TfToken("yoyodyne.overthruster"))
             == DOV({{TfToken("yoyodyne"), 0}}));

    TF_AXIOM(UsdProfileRegistry::GetDomains(TfToken("yoyodyne.ot.geom")) == DOV({
        {TfToken("usd"), 0}, {TfToken("yoyodyne"), 0},
        {TfToken("usd.geom"), 1}, {TfToken("yoyodyne.ot.geom"), 2}}));

    TF_AXIOM(UsdProfileRegistry::GetPluginDomains("core") == DOV({
        {TfToken("usd"), 0}}));
    TF_AXIOM(UsdProfileRegistry::GetPluginDomains("geom") == DOV({
        {TfToken("usd"), 0}, {TfToken("usd.geom"), 1}}));
    TF_AXIOM(UsdProfileRegistry::GetPluginDomains("yoyodyne") == DOV({
        {TfToken("usd"), 0}, {TfToken("yoyodyne"), 0},
        {TfToken("usd.geom"), 1}, {TfToken("yoyodyne.ot.geom"), 2}}));

    TF_AXIOM(UsdProfileRegistry::GetPluginDomains("nodomain").empty());
    TF_AXIOM(UsdProfileRegistry::GetPluginDomains("no.such.plugin").empty());
    TF_AXIOM(UsdProfileRegistry::GetDomains(TfToken("orphan")).empty());
    TF_AXIOM(UsdProfileRegistry::GetDomains(TfToken("no.such.capability")).empty());
    TF_AXIOM(UsdProfileRegistry::GetTypeDomains(TfType()).empty());

    printf("  TestDomains passed\n");
}

//----------------------------------------------------------------------------
// TestCoversCapabilities
//
// Factored from testUsdProfilesRegistry: verifies the full contract of
// CoversCapabilities — aggregate status, per-result population, excepted caps.
//
// Graph (testProfileVersions.json):
//   usd <- usd.geom.mesh <- usd.geom.nurbs
//                        <- profile.25.11
//   profile.26.08 <- usd.geom.nurbs (valid)
//                 <- profile.25.11  (deprecated)
//----------------------------------------------------------------------------

static void
TestCoversCapabilities()
{
    std::vector<std::string> errors;
    bool ok = Usd_ProfilesRegistryTestLoadFromFile(
        "testProfileVersions.json", &errors);
    TF_AXIOM(ok);
    TF_AXIOM(errors.empty());

    // All required caps reachable via valid paths
    {
        std::set<TfToken> required = {
            TfToken("usd.geom.mesh"), TfToken("usd"),
        };
        std::set<CR> results;
        QS status = UsdProfileRegistry::CoversCapabilities(
            TfToken("profile.25.11"), required, {}, &results);
        TF_AXIOM(status == QS::ValidPath);
        TF_AXIOM(results.size() == 2);
        TF_AXIOM(_ResultStatus(results, TfToken("usd.geom.mesh")) == QS::ValidPath);
        TF_AXIOM(_ResultStatus(results, TfToken("usd")) == QS::ValidPath);
    }

    // Mixed: valid + deprecated → DeprecationConflict aggregate
    {
        std::set<TfToken> required = {
            TfToken("usd.geom.nurbs"), TfToken("usd.geom.mesh"),
        };
        std::set<CR> results;
        QS status = UsdProfileRegistry::CoversCapabilities(
            TfToken("profile.26.08"), required, {}, &results);
        TF_AXIOM(status == QS::DeprecationConflict);
        TF_AXIOM(_ResultStatus(results, TfToken("usd.geom.nurbs")) == QS::ValidPath);
        TF_AXIOM(_ResultStatus(results, TfToken("usd.geom.mesh")) == QS::DeprecationConflict);
    }

    // One cap unreachable → NoPath aggregate, results still fully populated
    {
        std::set<TfToken> required = {
            TfToken("usd.geom.mesh"), TfToken("no.such.cap"),
        };
        std::set<CR> results;
        QS status = UsdProfileRegistry::CoversCapabilities(
            TfToken("profile.25.11"), required, {}, &results);
        TF_AXIOM(status == QS::NoPath);
        TF_AXIOM(results.size() == 2);
        TF_AXIOM(_ResultStatus(results, TfToken("usd.geom.mesh")) == QS::ValidPath);
        TF_AXIOM(_ResultStatus(results, TfToken("no.such.cap")) == QS::NoPath);
    }

    // Empty required → NoPath
    {
        QS status = UsdProfileRegistry::CoversCapabilities(
            TfToken("profile.25.11"), {});
        TF_AXIOM(status == QS::NoPath);
    }

    // Unknown perspective → NoPath
    {
        QS status = UsdProfileRegistry::CoversCapabilities(
            TfToken("no.such.profile"), {TfToken("usd.geom.mesh")});
        TF_AXIOM(status == QS::NoPath);
    }

    // Deprecated path only → Deprecated aggregate
    {
        std::set<TfToken> required = {TfToken("profile.25.11")};
        std::set<CR> results;
        QS status = UsdProfileRegistry::CoversCapabilities(
            TfToken("profile.26.08"), required, {}, &results);
        TF_AXIOM(status == QS::Deprecated);
        TF_AXIOM(_ResultStatus(results, TfToken("profile.25.11")) == QS::Deprecated);
    }

    // Excepted cap: per-result → Excepted, aggregate → NoPath
    {
        std::set<TfToken> required = {
            TfToken("usd.geom.mesh"), TfToken("usd"),
        };
        std::set<TfToken> ex = {TfToken("usd.geom.mesh")};
        std::set<CR> results;
        QS status = UsdProfileRegistry::CoversCapabilities(
            TfToken("profile.25.11"), required, ex, &results);
        TF_AXIOM(status == QS::NoPath);
        TF_AXIOM(_ResultStatus(results, TfToken("usd.geom.mesh")) == QS::Excepted);
        TF_AXIOM(_ResultStatus(results, TfToken("usd")) == QS::ValidPath);
    }

    // allowExceptions: excepted caps are excused, aggregate → Excepted
    {
        std::set<TfToken> required = {
            TfToken("usd.geom.mesh"), TfToken("usd"),
        };
        std::set<TfToken> ex = {TfToken("usd.geom.mesh")};
        std::set<CR> results;
        QS status = UsdProfileRegistry::CoversCapabilities(
            TfToken("profile.25.11"), required, ex, &results,
            /* allowExceptions */ true);
        TF_AXIOM(status == QS::Excepted);
        TF_AXIOM(_ResultStatus(results, TfToken("usd.geom.mesh")) == QS::Excepted);
        TF_AXIOM(_ResultStatus(results, TfToken("usd")) == QS::ValidPath);
    }

    // allowExceptions doesn't excuse a cap that isn't excepted
    {
        std::set<TfToken> required = {
            TfToken("usd.geom.mesh"), TfToken("no.such.cap"),
        };
        std::set<TfToken> ex = {TfToken("usd.geom.mesh")};
        QS status = UsdProfileRegistry::CoversCapabilities(
            TfToken("profile.25.11"), required, ex, nullptr, true);
        TF_AXIOM(status == QS::NoPath);
    }

    // Excepted cap not in required → no effect
    {
        std::set<TfToken> required = {TfToken("usd.geom.mesh")};
        std::set<TfToken> ex = {TfToken("usd.geom.nurbs")};
        QS status = UsdProfileRegistry::CoversCapabilities(
            TfToken("profile.25.11"), required, ex);
        TF_AXIOM(status == QS::ValidPath);
    }

    printf("  TestCoversCapabilities passed\n");
}

//----------------------------------------------------------------------------
// TestDeprecationPerspective
//
// Factored from testUsdProfilesRegistry: deprecation is perspective-aware.
// profile.26.08 sees usd.geom.mesh as DeprecationConflict because it reaches
// it via both the deprecated profile.25.11 edge and the valid nurbs→mesh path.
//----------------------------------------------------------------------------

static void
TestDeprecationPerspective()
{
    std::vector<std::string> errors;
    bool ok = Usd_ProfilesRegistryTestLoadFromFile(
        "testProfileVersions.json", &errors);
    TF_AXIOM(ok);
    TF_AXIOM(errors.empty());

    TF_AXIOM(UsdProfileRegistry::HasPredecessor(
        TfToken("profile.25.11"), TfToken("usd.geom.mesh")) == QS::ValidPath);
    TF_AXIOM(UsdProfileRegistry::HasPredecessor(
        TfToken("profile.26.08"), TfToken("profile.25.11")) == QS::Deprecated);
    TF_AXIOM(UsdProfileRegistry::HasPredecessor(
        TfToken("profile.26.08"), TfToken("usd.geom.nurbs")) == QS::ValidPath);
    TF_AXIOM(UsdProfileRegistry::HasPredecessor(
        TfToken("profile.26.08"), TfToken("usd.geom.mesh")) == QS::DeprecationConflict);

    printf("  TestDeprecationPerspective passed\n");
}

//----------------------------------------------------------------------------
// TestIsCompatibleWith
//
// End-to-end test of ClaimsAPI::IsCompatibleWith:
//   1. Load a registry (testProfileVersions.json).
//   2. Apply ClaimsAPI to an in-memory prim, record capability usages.
//   3. Declare profile compatibility (with and without exceptions).
//   4. Call IsCompatibleWith and check the QueryStatus and per-cap results.
//----------------------------------------------------------------------------

static void
TestIsCompatibleWith()
{
    std::vector<std::string> errors;
    bool ok = Usd_ProfilesRegistryTestLoadFromFile(
        "testProfileVersions.json", &errors);
    TF_AXIOM(ok);
    TF_AXIOM(errors.empty());

    UsdStageRefPtr stage = UsdStage::CreateInMemory();
    UsdPrim prim = stage->DefinePrim(SdfPath("/TestPrim"));
    UsdProfilesClaimsAPI api = UsdProfilesClaimsAPI::Apply(prim);
    TF_AXIOM(api);

    // Record capability usages
    api.SetCapabilityUsage(TfToken("usd.geom.mesh"), TfToken("hard"));
    api.SetCapabilityUsage(TfToken("usd"),           TfToken("hard"));

    // Profile not declared → NoPath without consulting the registry, and
    // any caller-supplied results are cleared.
    {
        std::set<CR> results = {
            {TfToken("stale.cap"), QS::NoPath},
        };
        TF_AXIOM(api.IsCompatibleWith(
            TfToken("profile.25.11"), &results) == QS::NoPath);
        TF_AXIOM(results.empty());
    }

    // Declare fully compatible; profile.25.11 covers both caps validly
    api.SetProfileCompatible(TfToken("profile.25.11"));
    {
        std::set<CR> results = {
            {TfToken("stale.cap"), QS::NoPath},
        };
        QS status = api.IsCompatibleWith(TfToken("profile.25.11"), &results);
        TF_AXIOM(status == QS::ValidPath);
        TF_AXIOM(results.size() == 2);
        TF_AXIOM(!_ResultContains(results, TfToken("stale.cap")));
        TF_AXIOM(_ResultContains(results, TfToken("usd.geom.mesh")));
        TF_AXIOM(_ResultContains(results, TfToken("usd")));
        TF_AXIOM(_ResultStatus(results, TfToken("usd.geom.mesh")) == QS::ValidPath);
        TF_AXIOM(_ResultStatus(results, TfToken("usd"))           == QS::ValidPath);
    }

    // Satisfies uses the same results contract.
    {
        std::set<CR> results = {
            {TfToken("stale.cap"), QS::NoPath},
        };
        TF_AXIOM(api.Satisfies(TfToken("usd.geom.mesh"), &results)
                 == QS::ValidPath);
        TF_AXIOM(!_ResultContains(results, TfToken("stale.cap")));
        TF_AXIOM(_ResultContains(results, TfToken("usd.geom.mesh")));
        TF_AXIOM(_ResultContains(results, TfToken("usd")));
    }

    // Declare compatible with profile.26.08 with usd.geom.mesh excepted.
    // profile.26.08 reaches usd.geom.mesh via DeprecationConflict; excepted
    // caps are reported as Excepted and make the aggregate NoPath.
    api.SetProfileCompatibleWithExceptions(
        TfToken("profile.26.08"), VtArray<TfToken>{TfToken("usd.geom.mesh")});
    {
        std::set<CR> results;
        QS status = api.IsCompatibleWith(TfToken("profile.26.08"), &results);
        TF_AXIOM(status == QS::NoPath);
        TF_AXIOM(_ResultStatus(results, TfToken("usd.geom.mesh")) == QS::Excepted);
    }

    // Prim with no capability usages: IsCompatibleWith returns NoPath and
    // clears any caller-supplied results.
    {
        UsdPrim empty = stage->DefinePrim(SdfPath("/NoCaps"));
        UsdProfilesClaimsAPI api2 = UsdProfilesClaimsAPI::Apply(empty);
        api2.SetProfileCompatible(TfToken("profile.25.11"));
        std::set<CR> results = {
            {TfToken("stale.cap"), QS::NoPath},
        };
        TF_AXIOM(api2.IsCompatibleWith(TfToken("profile.25.11"), &results)
                 == QS::NoPath);
        TF_AXIOM(results.empty());
    }

    printf("  TestIsCompatibleWith passed\n");
}

//----------------------------------------------------------------------------
// TestSatisfiesCapabilitiesResults
//
// SatisfiesCapabilities must clear a caller-supplied results set on every
// path, including an unknown target.
//----------------------------------------------------------------------------

static void
TestSatisfiesCapabilitiesResults()
{
    std::vector<std::string> errors;
    bool ok = Usd_ProfilesRegistryTestLoadFromFile(
        "testProfileVersions.json", &errors);
    TF_AXIOM(ok);
    TF_AXIOM(errors.empty());

    const std::set<TfToken> provided = {
        TfToken("usd.geom.nurbs"),
        TfToken("usd.geom.mesh"),
        TfToken("usd"),
    };

    {
        std::set<CR> results = {
            {TfToken("stale.cap"), QS::NoPath},
        };
        QS status = UsdProfileRegistry::SatisfiesCapabilities(
            TfToken("usd.geom.nurbs"), provided, &results);
        TF_AXIOM(status == QS::ValidPath);
        TF_AXIOM(results.size() == 3);
        TF_AXIOM(!_ResultContains(results, TfToken("stale.cap")));
        TF_AXIOM(_ResultStatus(results, TfToken("usd.geom.nurbs"))
                 == QS::ValidPath);
    }

    {
        std::set<CR> results = {
            {TfToken("stale.cap"), QS::NoPath},
        };
        QS status = UsdProfileRegistry::SatisfiesCapabilities(
            TfToken("no.such.target"), provided, &results);
        TF_AXIOM(status == QS::NoPath);
        TF_AXIOM(results.empty());
    }

    printf("  TestSatisfiesCapabilitiesResults passed\n");
}

//----------------------------------------------------------------------------
// TestUsageClassPolicy
//
// IsCompatibleWith is the strict composition-level check: hard, soft, and
// enhancement usages are all required. The classes remain readable for a
// caller implementing an accommodative policy.
//----------------------------------------------------------------------------

static void
TestUsageClassPolicy()
{
    std::vector<std::string> errors;
    bool ok = Usd_ProfilesRegistryTestLoadFromFile(
        "testUsageClasses.json", &errors);
    TF_AXIOM(ok);
    TF_AXIOM(errors.empty());

    UsdStageRefPtr stage = UsdStage::CreateInMemory();
    UsdPrim prim = stage->DefinePrim(SdfPath("/ClassPrim"));
    UsdProfilesClaimsAPI api = UsdProfilesClaimsAPI::Apply(prim);
    TF_AXIOM(api);

    api.SetCapabilityUsage(TfToken("usd.hard"), TfToken("hard"));
    api.SetCapabilityUsage(TfToken("usd.soft"), TfToken("soft"));
    api.SetCapabilityUsage(
        TfToken("usd.enhancement"), TfToken("enhancement"));
    api.SetProfileCompatible(TfToken("profile.basic"));

    TF_AXIOM(api.GetCapabilityUsage(TfToken("usd.hard")) == TfToken("hard"));
    TF_AXIOM(api.GetCapabilityUsage(TfToken("usd.soft")) == TfToken("soft"));
    TF_AXIOM(api.GetCapabilityUsage(TfToken("usd.enhancement"))
             == TfToken("enhancement"));

    std::set<CR> results = {
        {TfToken("stale.cap"), QS::NoPath},
    };
    QS status = api.IsCompatibleWith(TfToken("profile.basic"), &results);
    TF_AXIOM(status == QS::NoPath);
    TF_AXIOM(results.size() == 3);
    TF_AXIOM(!_ResultContains(results, TfToken("stale.cap")));
    TF_AXIOM(_ResultStatus(results, TfToken("usd.hard")) == QS::ValidPath);
    TF_AXIOM(_ResultStatus(results, TfToken("usd.soft")) == QS::NoPath);
    TF_AXIOM(_ResultStatus(results, TfToken("usd.enhancement"))
             == QS::NoPath);

    // An unknown usage is also required and reported as NoPath.
    UsdPrim unknown = stage->DefinePrim(SdfPath("/Unknown"));
    UsdProfilesClaimsAPI apiUnknown = UsdProfilesClaimsAPI::Apply(unknown);
    apiUnknown.SetCapabilityUsage(TfToken("no.such.cap"), TfToken("soft"));
    apiUnknown.SetProfileCompatible(TfToken("profile.basic"));
    results = {{TfToken("stale.cap"), QS::NoPath}};
    status = apiUnknown.IsCompatibleWith(TfToken("profile.basic"), &results);
    TF_AXIOM(status == QS::NoPath);
    TF_AXIOM(_ResultStatus(results, TfToken("no.such.cap")) == QS::NoPath);

    printf("  TestUsageClassPolicy passed\n");
}

//----------------------------------------------------------------------------
// TestInstanceQueries
//
// ClaimsAPI queries compose through an instance root and an instance proxy.
// PopulateCapabilityUsages warns and does not write on an instance.
//----------------------------------------------------------------------------

static void
TestInstanceQueries()
{
    std::vector<std::string> errors;
    bool ok = Usd_ProfilesRegistryTestLoadFromFile(
        "testProfileVersions.json", &errors);
    TF_AXIOM(ok);
    TF_AXIOM(errors.empty());

    UsdStageRefPtr stage = UsdStage::CreateInMemory();

    UsdPrim ref = stage->DefinePrim(SdfPath("/Ref"));
    UsdProfilesClaimsAPI refApi = UsdProfilesClaimsAPI::Apply(ref);
    refApi.SetCapabilityUsage(TfToken("usd.geom.mesh"), TfToken("hard"));
    refApi.SetCapabilityUsage(TfToken("usd"), TfToken("hard"));
    refApi.SetProfileCompatible(TfToken("profile.25.11"));

    UsdPrim refChild = stage->DefinePrim(SdfPath("/Ref/Child"));
    UsdProfilesClaimsAPI childApi = UsdProfilesClaimsAPI::Apply(refChild);
    childApi.SetCapabilityUsage(TfToken("usd"), TfToken("hard"));
    childApi.SetProfileCompatible(TfToken("profile.25.11"));

    UsdPrim inst = stage->DefinePrim(SdfPath("/Inst"));
    inst.GetReferences().AddInternalReference(SdfPath("/Ref"));
    inst.SetInstanceable(true);
    TF_AXIOM(inst.IsInstance());

    UsdProfilesClaimsAPI instApi(inst);
    TF_AXIOM(instApi);
    TF_AXIOM(instApi.IsCompatibleWith(TfToken("profile.25.11"))
             == QS::ValidPath);

    UsdPrim proxy = stage->GetPrimAtPath(SdfPath("/Inst/Child"));
    TF_AXIOM(proxy);
    UsdProfilesClaimsAPI proxyApi(proxy);
    TF_AXIOM(proxyApi);
    TF_AXIOM(proxyApi.IsCompatibleWith(TfToken("profile.25.11"))
             == QS::ValidPath);

    // Populate computes but refuses to write on an instance root.
    VtDictionary before = instApi.GetCapabilityUsages();
    VtDictionary merged = instApi.PopulateCapabilityUsages();
    TF_AXIOM(!merged.empty());
    TF_AXIOM(instApi.GetCapabilityUsages() == before);

    printf("  TestInstanceQueries passed\n");
}

//----------------------------------------------------------------------------
// TestValidationSeverity
//
// Structural/type errors fail the loader; presentation metadata degrades to
// defaults with warnings; unknown metadata is ignored.
//----------------------------------------------------------------------------

static bool
_LoadWithDiagnostics(const char* file,
                     std::vector<std::string>* errors,
                     std::vector<std::string>* warnings)
{
    TfDiagnosticTrap trap;
    const bool ok = Usd_ProfilesRegistryTestLoadFromFile(file, errors);
    if (warnings) {
        trap.ForEach([&](TfDiagnosticBase const& d) {
            warnings->push_back(d.GetCommentary());
        });
    }
    trap.Clear();
    return ok;
}

static bool
_DiagnosticsContain(const std::vector<std::string>& diags,
                    const std::string& needle)
{
    for (const std::string& d : diags) {
        if (d.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

static void
TestValidationSeverity()
{
    const auto expectFail = [](const char* file, const char* expected) {
        std::vector<std::string> errors;
        std::vector<std::string> warnings;
        const bool ok = _LoadWithDiagnostics(file, &errors, &warnings);
        TF_AXIOM(!ok);
        TF_AXIOM(!errors.empty());
        TF_AXIOM(_DiagnosticsContain(errors, expected));
    };

    expectFail("testInvalidProfilesType.json", "Profiles");
    expectFail("testInvalidCapabilitiesType.json", "Capabilities");
    expectFail("testInvalidStylesType.json", "CapabilityStyles");
    expectFail("testInvalidCapabilityEntry.json",
               "Expected object for capability");
    expectFail("testInvalidPredecessorsType.json", "predecessors");
    expectFail("testInvalidPredecessorEntry.json", "redecessor");
    expectFail("testInvalidFlagTypes.json", "isProfile");

    // Presentation fields and non-string style values warn and use defaults.
    {
        std::vector<std::string> errors;
        std::vector<std::string> warnings;
        const bool ok =
            _LoadWithDiagnostics("testPresentationWarnings.json",
                                 &errors, &warnings);
        TF_AXIOM(ok);
        TF_AXIOM(errors.empty());
        TF_AXIOM(!warnings.empty());
        TF_AXIOM(_DiagnosticsContain(warnings, "Expected string for"));

        VtDictionary md =
            UsdProfileRegistry::GetCapabilityMetadata(TfToken("warn.cap"));
        TF_AXIOM(md.count("name"));
        TF_AXIOM(md["name"].Get<std::string>() == "warn.cap");
        TF_AXIOM(UsdProfileRegistry::GetStyleForCapability(TfToken("warn.cap"))
                 .IsEmpty());
        TF_AXIOM(
            UsdProfileRegistry::GetCapabilityStyles().count(
                TfToken("badstyle")) == 0);
    }

    // Unknown keys are ignored without warnings.
    {
        std::vector<std::string> errors;
        std::vector<std::string> warnings;
        const bool ok =
            _LoadWithDiagnostics("testUnknownMetadata.json",
                                 &errors, &warnings);
        TF_AXIOM(ok);
        TF_AXIOM(errors.empty());
        TF_AXIOM(warnings.empty());
    }

    // Duplicate capability/style/edge conflicts warn but load deterministically.
    {
        std::vector<std::string> errors;
        std::vector<std::string> warnings;
        const bool ok =
            _LoadWithDiagnostics("testDuplicateWarnings.json",
                                 &errors, &warnings);
        TF_AXIOM(ok);
        TF_AXIOM(errors.empty());
        TF_AXIOM(warnings.size() >= 3);
        TF_AXIOM(_DiagnosticsContain(warnings, "Duplicate capability"));
        TF_AXIOM(_DiagnosticsContain(warnings, "Duplicate capability style"));
        TF_AXIOM(_DiagnosticsContain(
            warnings, "Conflicting duplicate predecessor"));

        VtDictionary md =
            UsdProfileRegistry::GetCapabilityMetadata(TfToken("dup.cap"));
        TF_AXIOM(md.count("name"));
        TF_AXIOM(md["name"].Get<std::string>() == "Dup A");

        const auto styles = UsdProfileRegistry::GetCapabilityStyles();
        TF_AXIOM(styles.count(TfToken("shared")));
        TF_AXIOM(styles.at(TfToken("shared")) == "a");

        const auto preds =
            UsdProfileRegistry::GetPredecessors(TfToken("dup.cap"));
        TF_AXIOM(preds.size() == 1);
        TF_AXIOM(preds.begin()->capability == TfToken("usd"));
        TF_AXIOM(preds.begin()->status == QS::DeprecationConflict);
    }

    printf("  TestValidationSeverity passed\n");
}

//----------------------------------------------------------------------------
// TestDomainGrouping
//
// Documentation grouping prefers the most specific domain and falls back to
// the per-capability subgraph tag. This is the replacement for the unused
// CapabilityGroups metadata.
//----------------------------------------------------------------------------

static void
TestDomainGrouping()
{
    std::vector<std::string> errors;
    bool ok = Usd_ProfilesRegistryTestLoadFromFile(
        "testDomains.json", &errors);
    TF_AXIOM(ok);
    TF_AXIOM(errors.empty());

    const std::string mermaid = UsdProfilesMermaid({});
    TF_AXIOM(mermaid.find("subgraph sg_usd[") != std::string::npos);
    TF_AXIOM(mermaid.find("subgraph sg_usd_geom[") != std::string::npos);
    TF_AXIOM(mermaid.find("subgraph sg_yoyodyne[") != std::string::npos);
    TF_AXIOM(mermaid.find("subgraph sg_yoyodyne_ot_geom[")
             != std::string::npos);
    TF_AXIOM(mermaid.find("subgraph sg_Foundation")
             == std::string::npos);

    // Nodes resolve into their deepest domain bucket.
    TF_AXIOM(mermaid.find("usd_core_colorspace") != std::string::npos);
    TF_AXIOM(mermaid.find("usd_geom_mesh") != std::string::npos);
    TF_AXIOM(mermaid.find("yoyodyne_ot_geom") != std::string::npos);

    const std::string markdown = UsdProfilesMarkdown();
    TF_AXIOM(markdown.find("### usd\n") != std::string::npos);
    TF_AXIOM(markdown.find("### usd.geom\n") != std::string::npos);

    const std::string dot = UsdProfilesDot();
    TF_AXIOM(dot.find("label=\"usd.geom\"") != std::string::npos);

    // Domain-less graphs still use subgraph tags.
    ok = Usd_ProfilesRegistryTestLoadFromFile("testBasicDAG.json", &errors);
    TF_AXIOM(ok);
    TF_AXIOM(errors.empty());
    const std::string fallback = UsdProfilesMermaid({});
    TF_AXIOM(fallback.find("subgraph sg_Foundation[") != std::string::npos);
    TF_AXIOM(fallback.find("subgraph sg_Extensions[") != std::string::npos);

    printf("  TestDomainGrouping passed\n");
}

//----------------------------------------------------------------------------
// main
//----------------------------------------------------------------------------

int
main(int argc, char* argv[])
{
    printf("testUsdProfilesProfiles\n");

    Usd_ProfilesRegistryTestClear();
    TestIsProfile();

    Usd_ProfilesRegistryTestClear();
    TestDomains();

    Usd_ProfilesRegistryTestClear();
    TestCoversCapabilities();

    Usd_ProfilesRegistryTestClear();
    TestDeprecationPerspective();

    Usd_ProfilesRegistryTestClear();
    TestIsCompatibleWith();

    Usd_ProfilesRegistryTestClear();
    TestSatisfiesCapabilitiesResults();

    Usd_ProfilesRegistryTestClear();
    TestUsageClassPolicy();

    Usd_ProfilesRegistryTestClear();
    TestInstanceQueries();

    Usd_ProfilesRegistryTestClear();
    TestValidationSeverity();

    Usd_ProfilesRegistryTestClear();
    TestDomainGrouping();

    Usd_ProfilesRegistryTestClear();
    printf("All tests passed\n");
    return 0;
}
