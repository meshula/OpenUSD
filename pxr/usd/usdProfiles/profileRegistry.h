//
// Copyright 2026 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//
#ifndef PXR_USD_PROFILE_REGISTRY_H
#define PXR_USD_PROFILE_REGISTRY_H

/// \file usdProfiles/profileRegistry.h

#include "pxr/usd/usdProfiles/api.h"
#include "pxr/usd/usd/prim.h"
#include "pxr/base/tf/type.h"
#include "pxr/base/tf/weakBase.h"
#include "pxr/base/tf/singleton.h"
#include "pxr/base/tf/staticTokens.h"
#include "pxr/base/tf/token.h"
#include "pxr/base/vt/dictionary.h"
#include "pxr/base/js/types.h"

#include <memory>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE

/// \class UsdProfileRegistry
///
/// A singleton that manages profile capabilities and their relationships.
/// The profile registry collects capability information from plugins and
/// provides methods to query capabilities and their relationships.
///
/// \section profile_threadsafety UsdProfileRegistry Threadsafety
///
/// UsdProfileRegistry serves performance-critical clients that operate under the
/// STL threading model, and therefore itself follows that model in order
/// to avoid locking during queries.
///
class UsdProfileRegistry : public TfSingleton<UsdProfileRegistry>
{
    UsdProfileRegistry(const UsdProfileRegistry&) = delete;
    UsdProfileRegistry& operator=(const UsdProfileRegistry&) = delete;
    public:
    /// Result of a predecessor reachability query.
    /// \see HasPredecessor
    enum class QueryStatus {
        /// No path exists from \p capability to the candidate.
        NoPath,
        /// A non-deprecated path exists.
        ValidPath,
        /// All paths to the candidate pass through at least one deprecated edge.
        Deprecated,
        /// Both deprecated and non-deprecated paths exist.
        DeprecationConflict,
        /// The capability is reachable but was explicitly excluded by the caller
        /// via the \p excepted parameter of \c CoversCapabilities.
        /// Treated as \c NoPath for aggregate coverage purposes, but reported
        /// distinctly so callers can distinguish "not present" from "present but
        /// intentionally excluded".
        Excepted,
        /// A cycle was detected in the graph (indicates malformed data).
        CycleFound,
    };

    /// Shared helper: parse Capabilities, CapabilityStyles, and
    /// Subgraphs from a "Profiles" JsObject into the graph.
    /// If \p declaredDomains is non-null, it receives the capabilities in
    /// \p profileData that are tagged with \c "isDomain": true.
    ///
    /// Duplicate capability ids and capability-style keys keep the first
    /// definition encountered; later definitions are ignored (with a
    /// warning). Production plugin loading sorts plugins by name, then path,
    /// before calling this, so precedence is deterministic. Direct callers
    /// control their own merge order.
    ///
    /// Malformed structural data emits error diagnostics and returns false.
    /// Wrong-typed presentation fields warn and fall back to defaults. Unknown
    /// keys are ignored.
    USDPROFILES_API bool MergeProfileData(
        const JsObject& profileData,
        std::set<TfToken>* declaredDomains = nullptr);

    /// Test whether \p capability is known to the registry.
    USDPROFILES_API static bool HasCapability(const TfToken& capability);

    /// Return true if \p capability is tagged as a profile node
    /// (i.e., declared with \c "isProfile": true in plugInfo.json).
    /// Returns false for unknown capabilities.
    /// \sa HasCapability
    USDPROFILES_API static bool IsProfile(const TfToken& capability);

    /// Return true if \p capability is tagged as a domain node
    /// (i.e., declared with \c "isDomain": true in plugInfo.json).
    /// Returns false for unknown capabilities.
    /// \sa HasCapability
    USDPROFILES_API static bool IsDomain(const TfToken& capability);

    /// Return metadata associated with \p capability as a \c VtDictionary with
    /// keys \c name, \c docstring, \c style, \c subgraph, \c isProfile,
    /// and \c isDomain.
    /// Returns an empty dictionary if the capability is unknown.
    /// \sa HasCapability
    USDPROFILES_API static
    VtDictionary GetCapabilityMetadata(const TfToken& capability);

    /// Per-capability query result.
    /// Ordered by capability token only; status is payload, not identity.
    struct CapabilityResult {
        TfToken capability;
        QueryStatus status;

        bool operator<(const CapabilityResult& rhs) const {
            return capability < rhs.capability;
        }
    };

    /// Return all direct predecessors (incoming edges) of \p capability.
    /// Each entry carries the predecessor token and a \c QueryStatus:
    /// \c ValidPath or \c Deprecated for a single edge. If duplicate edges
    /// name the same predecessor with conflicting deprecation, the entry is
    /// reported as \c DeprecationConflict, matching \c HasPredecessor.
    /// Returns an empty set if \p capability is unknown or has no predecessors.
    /// \sa HasCapability
    USDPROFILES_API static
    std::set<CapabilityResult> GetPredecessors(const TfToken& capability);

    /// Return the full transitive closure of all ancestors of \p capability.
    /// Each entry carries the ancestor token and the best \c QueryStatus of
    /// any path from \p capability to that ancestor (\c ValidPath,
    /// \c Deprecated, or \c DeprecationConflict).
    /// Does not include \p capability itself.
    /// Returns an empty set if \p capability is unknown or has no predecessors.
    /// \sa HasCapability
    USDPROFILES_API static
    std::set<CapabilityResult> GetTransitivePredecessors(const TfToken& capability);

    /// Parse the \c _vN version suffix from a capability token.
    /// Returns the base name and integer version. The unversioned form
    /// (e.g. \c usd.physics) returns \c -1; \c _v0 is a versioned form and
    /// returns \c 0.
    /// Examples:
    /// \li \c usd.physics      → {usd.physics, -1}
    /// \li \c usd.physics_v0   → {usd.physics, 0}
    /// \li \c usd.physics_v2   → {usd.physics, 2}
    /// \li \c yoyo.foo_v10     → {yoyo.foo, 10}
    USDPROFILES_API static 
    std::pair<TfToken, int> ParseCapabilityVersion(const TfToken& capability);

    /// Return the highest registered form of the base name for \p capability,
    /// applying the versioning precedence rules from §6 of the Profiles spec:
    /// - A versioned form (\c _vN, including \c _v0) is preferred over the
    ///   unversioned base name.
    /// - Among multiple versioned forms, the highest N wins.
    ///
    /// The input's own version does not constrain the result: \c _v1 and
    /// \c _v9 both resolve to the highest registered versioned sibling. When
    /// no versioned form is registered, the unversioned base is used if it is
    /// registered. Returns an empty \c TfToken if no form of the base is
    /// registered.
    ///
    /// Resolving queries cannot address the literal unversioned node while a
    /// versioned sibling exists. Direct graph queries (\c HasCapability,
    /// \c GetPredecessors, \c GetTransitivePredecessors) take literal tokens.
    USDPROFILES_API static TfToken ResolveCapability(const TfToken& capability);

    /// Return whether \p capabilityA has \p capabilityB anywhere in its
    /// predecessor DAG (i.e., A transitively depends on B).
    /// Both tokens are resolved via \c ResolveCapability before the DAG query.
    /// Returns \c NoPath if either resolved capability is unknown or if A == B.
    /// \sa HasCapability
    USDPROFILES_API static QueryStatus HasPredecessor(const TfToken& capabilityA,
                                                      const TfToken& capabilityB);

    /// Return whether \p perspective transitively reaches every capability in
    /// \p required, and with what deprecation status.
    ///
    /// \p perspective and each token in \p required are resolved via
    /// \c ResolveCapability before the DAG query, so unversioned names
    /// automatically match the highest registered versioned form.
    ///
    /// \p excepted is an optional caller-supplied set of capabilities to
    /// exclude from coverage. A required capability whose resolved token
    /// appears in \p excepted is reported with status \c Excepted rather than
    /// its DAG-derived status.
    ///
    /// By default an \c Excepted capability is treated as \c NoPath for the
    /// aggregate: an exception records that a capability is unsupported, it
    /// does not excuse it. If \p allowExceptions is true, \c Excepted
    /// capabilities are excused instead, and a query that passes only because
    /// of them returns \c Excepted. This allows callers to express "profile X
    /// is satisfied under these known exclusions" without modifying the
    /// registry.
    ///
    /// The aggregate \c QueryStatus precedence is:
    /// \c NoPath > \c DeprecationConflict > \c Excepted > \c Deprecated > \c ValidPath.
    /// \c CycleFound is treated as \c NoPath in the aggregate.
    ///
    /// If \p results is non-null it is populated with one entry per required
    /// capability. Each entry's \c capability field holds the \e resolved token
    /// (which may differ from the input if a higher versioned form was found),
    /// and \c status holds that capability's individual \c QueryStatus.
    /// \p results is cleared at entry, including on early \c NoPath returns.
    ///
    /// Degradation classes are not consulted here; \p required is a capability
    /// set. Callers that need class-sensitive behavior should construct it
    /// from \c UsdProfilesClaimsAPI::GetCapabilityUsages().
    ///
    /// Returns \c NoPath (with an empty \p results) if \p perspective is
    /// unknown after resolution, or if \p required is empty.
    /// \sa HasCapability
    USDPROFILES_API static
    QueryStatus CoversCapabilities(
                    const TfToken& perspective,
                    const std::set<TfToken>& required,
                    const std::set<TfToken>& excepted = {},
                    std::set<CapabilityResult>* results = nullptr,
                    bool allowExceptions = false);

    /// Return whether the capabilities in \p provided satisfy everything
    /// \p target requires, and with what deprecation status.
    ///
    /// This is the converse of \c CoversCapabilities. \c CoversCapabilities
    /// asks "does \p perspective support everything in \p required?" (a
    /// consumer-side question: can this runtime handle this asset?).
    /// \c SatisfiesCapabilities asks "does \p provided include everything
    /// \p target depends on?" (a producer-side question: does this asset
    /// have every prerequisite for this capability or profile?).
    ///
    /// The requirements of \p target are its full transitive predecessor set
    /// (see \c GetTransitivePredecessors), plus \p target itself unless it is
    /// a profile. Profiles are bundles of requirements, not something an
    /// asset provides directly.
    ///
    /// \p target and each token in \p provided are resolved via
    /// \c ResolveCapability before comparison.
    ///
    /// If \p results is non-null it is populated with one entry per
    /// requirement. Requirements found in \p provided carry the status of the
    /// best path from \p target to them (\c ValidPath, \c Deprecated, or
    /// \c DeprecationConflict); \p target itself is reported as \c ValidPath.
    /// Requirements missing from \p provided are reported as \c NoPath.
    /// \p results is cleared at entry, including on early \c NoPath returns.
    ///
    /// This is a capability-set question; degradation classes are not
    /// consulted. \p provided is the set of capabilities the prim has.
    ///
    /// The aggregate follows the same precedence as \c CoversCapabilities:
    /// \c NoPath > \c DeprecationConflict > \c Deprecated > \c ValidPath.
    ///
    /// Returns \c NoPath (with an empty \p results) if \p target is unknown
    /// after resolution.
    /// \sa CoversCapabilities, HasCapability
    USDPROFILES_API static
    QueryStatus SatisfiesCapabilities(
                    const TfToken& target,
                    const std::set<TfToken>& provided,
                    std::set<CapabilityResult>* results = nullptr);

    // When traversing scene subtrees with many prims, a cache is necessary
    // to eliminate redundant data checks.
    using TypeCapabilityCache =
        std::unordered_map<TfType, std::set<TfToken>, TfHash>;

    /// Return the union of \c impliesCapabilities declared on \p schemaType
    /// and all of its ancestor types as a set of capability tokens.
    ///
    /// Implications carry the capability identity. Usage strength
    /// (\c hard / \c soft / \c enhancement) is recorded in claims authored via
    /// \c UsdProfilesClaimsAPI, not on the implication.
    ///
    /// A non-array \c impliesCapabilities value is ignored; non-string entries
    /// are skipped; unknown capability tokens are preserved. Declarations from
    /// every ancestor type are unioned.
    ///
    /// If \p typeCache is non-null, it is checked first and populated
    /// on misses.
    ///
    /// Returns an empty set if the \p type is unknown or no ancestor
    /// declares any implied capabilities.
    ///
    /// Results are cached on first call per \c TfType.
    USDPROFILES_API static
    std::set<TfToken> GetTypeImpliedCapabilities(const TfType& type,
                               TypeCapabilityCache* typeCache = nullptr);

    /// Deprecated
    USDPROFILES_API static
    std::set<TfToken> GetSchemaImpliedCapabilities(const TfType& schemaType,
                                 TypeCapabilityCache* typeCache = nullptr) {
        return GetTypeImpliedCapabilities(schemaType, typeCache);
    }

    /// Deprecated
    USDPROFILES_API static
    std::set<TfToken> GetFileFormatImpliedCapabilities(const TfType& formatType,
                                     TypeCapabilityCache* typeCache = nullptr) {
        return GetTypeImpliedCapabilities(formatType, typeCache);
    }

    struct PrimCapabilityCache {
        TypeCapabilityCache typeCache;

        // Layer -> resolved file-format TfType. Cached so repeated prims do not
        // re-resolve the format; the implication itself is cached in typeCache.
        std::map<SdfLayerRefPtr, TfType> layerCache;
    };
    USDPROFILES_API static
    std::set<TfToken> GetPrimImpliedCapabilities(const UsdPrim& prim,
                               PrimCapabilityCache* typeCache = nullptr);

    /// Return the set of all capabilities known to the registry.
    USDPROFILES_API static std::set<TfToken> GetAllCapabilities();

    /// Return the set of all profiles known to the registry. Profiles are
    /// capabilities declared with \c "isProfile": true in plugInfo.json.
    USDPROFILES_API static std::set<TfToken> GetAllProfiles();

    /// Return the set of all domains known to the registry. Domains are
    /// capabilities declared with \c "isDomain": true in plugInfo.json.
    USDPROFILES_API static std::set<TfToken> GetAllDomains();

    /// A list of (domain, order) pairs, sorted by order and then by token.
    ///
    /// A domain's order is the length of the longest chain of domain nodes
    /// from a root of the capability DAG to that domain, minus one.
    /// Non-domain nodes on the chain do not count. A root domain such as
    /// \c usd has order 0; \c usd.geom, whose nearest domain ancestor is
    /// \c usd, has order 1.
    using DomainOrderVector = std::vector<std::pair<TfToken, int>>;

    /// Return the domains among \p capability and its transitive
    /// predecessors, each with its order. Deprecated edges are followed.
    /// Returns an empty vector if \p capability is unknown or no domain is
    /// reached.
    /// \sa GetTransitivePredecessors
    USDPROFILES_API static
    DomainOrderVector GetDomains(const TfToken& capability);

    /// Return the domains declared by the plugin that defines \p type, plus
    /// their domain ancestors, each with its order.
    ///
    /// Only the plugin's declared domains contribute; capabilities implied
    /// by the type via \c impliesCapabilities do not.
    ///
    /// Returns an empty vector if \p type is unknown, has no plugin, or its
    /// plugin declares no domain.
    /// \sa GetPluginDomains
    USDPROFILES_API static
    DomainOrderVector GetTypeDomains(const TfType& type);

    /// Return the domains declared by the plugin named \p pluginName, plus
    /// their domain ancestors, each with its order.
    /// Returns an empty vector if the plugin is unknown or declares no
    /// domain.
    /// \sa GetTypeDomains
    USDPROFILES_API static
    DomainOrderVector GetPluginDomains(const std::string& pluginName);

    /// Extract just the capability tokens from a \c CapabilityResult set,
    /// discarding the per-entry status.
    USDPROFILES_API
    static std::set<TfToken>
    CapabilityResultsToTokens(const std::set<CapabilityResult>& results) {
        std::set<TfToken> tokens;
        for (const auto& r : results) {
            tokens.insert(r.capability);
        }
        return tokens;
    }

    // Style, Subgraph, DocString, and DisplayName are all meant for 
    // visualization purposes. Styles can be used to give a capability a distinct
    // appearance, subgraph can be used to group capabilities into a box.

    /// Get the style token for a given capability
    USDPROFILES_API static TfToken GetStyleForCapability(const TfToken& capability);

    /// Get the subgraph name for a given capability
    USDPROFILES_API static TfToken GetSubgraphForCapability(const TfToken& capability);

    /// Get docstring for a given capability
    USDPROFILES_API static std::string GetDocString(const TfToken& capability);

    /// Get display name for a given capability
    USDPROFILES_API static std::string GetDisplayName(const TfToken& capability);

    /// Get all capability styles
    USDPROFILES_API static std::map<TfToken, std::string> GetCapabilityStyles();

private:
    friend class Usd_ProfilesRegistryTestAccess;
    friend class TfSingleton<UsdProfileRegistry>;

    UsdProfileRegistry();
    ~UsdProfileRegistry();

    /// Return the single \c UsdProfileRegistry instance.
    static UsdProfileRegistry& GetInstance();

    void _RegisterFromPlugins();

    // Warn about declared plugin domains that are not domains in the graph.
    void _ValidatePluginDomains(std::vector<std::string>* errors) const;

    // Union of GetDomains over \p domains, deduplicated and sorted.
    static DomainOrderVector _GetDomainsUnion(const std::set<TfToken>& domains);

    class _CapabilityGraph;
    std::unique_ptr<_CapabilityGraph> _capabilityGraph;

    // Store styles and groups defined in plugins
    std::map<TfToken, std::string> _capabilityStyles;

    // Domains declared by each plugin, keyed by plugin name.
    std::map<std::string, std::set<TfToken>> _pluginDomains;
};

USDPROFILES_API_TEMPLATE_CLASS(TfSingleton<UsdProfileRegistry>);

PXR_NAMESPACE_CLOSE_SCOPE

#endif // PXR_USD_PROFILE_REGISTRY_H

