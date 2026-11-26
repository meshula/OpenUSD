# Overview

UsdProfiles provides infrastructure for capability-based profile compatibility
queries in USD scenes. It answers questions like: "does this prim satisfy the
requirements of profile X?" and "which USD capabilities does this prim use?"

UsdProfiles has two main components:

- **UsdProfileRegistry** — a singleton that loads capability metadata from
  plugins and exposes the capability DAG for querying.
- **UsdProfilesClaimsAPI** — a prim-level applied schema that records which
  capabilities a prim uses and which profiles it has been declared compatible
  with.

(usdProfiles_capability_dag)=
## The Capability DAG

Capabilities are named features of the USD format, identified by reverse-domain
tokens such as `usd`, `usd.geom.mesh`, or `usd.shading.mtlx`. They are
organized as a directed acyclic graph (DAG) where an edge from capability A to
capability B means "A depends on B" — a prim that uses A implicitly relies on
everything B requires.

Edges can be marked **deprecated**, indicating that a path through that edge
represents an older, superseded route. This lets the registry report three
distinct reachability states for a given ancestor:

- `ValidPath` — reachable via at least one non-deprecated path.
- `Deprecated` — only reachable via deprecated paths.
- `DeprecationConflict` — reachable via both deprecated and non-deprecated
  paths.

### Registering Capabilities via Plugins

Capabilities are registered through `plugInfo.json` entries. The registry
discovers and merges all registered capability data at startup:

```{code-block} json
{
    "Plugins": [{
        "Info": {
            "Profiles": {
                "Capabilities": {
                    "usd": {
                        "name": "USD",
                        "docstring": "Root USD capability",
                        "style": "core",
                        "subgraph": "Foundation"
                    },
                    "usd.geom.mesh": {
                        "predecessors": ["usd"],
                        "name": "Polygon Mesh",
                        "docstring": "Polygonal mesh geometry",
                        "style": "core"
                    },
                    "studio.vfx.25.11": {
                        "predecessors": ["usd.geom.mesh"],
                        "name": "VFX Profile 25.11",
                        "docstring": "November 2025 VFX pipeline profile",
                        "style": "profile",
                        "isProfile": true
                    },
                    "studio.vfx.26.08": {
                        "predecessors": [
                            "usd.geom.mesh",
                            { "name": "studio.vfx.25.11", "deprecated": true }
                        ],
                        "name": "VFX Profile 26.08",
                        "docstring": "August 2026 VFX pipeline profile",
                        "style": "profile",
                        "isProfile": true
                    }
                },
                "CapabilityStyles": {
                    "core":    "fill:#cce5ff,stroke:#004085",
                    "profile": "fill:#d4edda,stroke:#155724"
                }
            }
        },
        "Name": "MyStudioCapabilities",
        "Type": "resource"
    }]
}
```

Every capability graph must contain a root node named `usd`. Other, disjunct
roots are allowed; for example, a vendor may root its own taxonomy at
`yoyodyne` alongside `usd`. Root names are unique: a repeated root name is the
same node, not a second root.

#### Merge order and duplicate definitions

Plugins are merged in ascending plugin-name order; the plugin path is only a
tiebreak for same-name plugins. Within one `Profiles` block, keys are visited
in lexicographic order. Duplicate capability ids and capability-style keys keep
the first definition and warn when a later definition conflicts, so the
lowest-named plugin wins. Duplicate predecessor entries are preserved as a
conflict: a valid and a deprecated edge to the same predecessor reports
`DeprecationConflict`.

Plugin names and paths must still be unique. Core Plug resolves duplicate
plugin identity before `UsdProfiles` sees the plugin list: a repeated path is
ignored, and when the same plugin Name appears at different paths the first
registration wins while discovery order is undefined. Only the winning
plugin's `Info.Profiles` is merged. Treat duplicate names or paths as a
configuration error outside the deterministic merge guarantee.

#### Validation and diagnostics

`Info.Profiles` is validated when the registry loads:

| Condition | Severity | Effect |
|---|---|---|
| wrong-typed `Profiles` / `Capabilities` / `CapabilityStyles` | error | reject the block |
| capability entry not an object | error | skip the entry |
| `predecessors` not an array, or a malformed predecessor entry | error | reject the capability |
| non-bool `deprecated` / `isProfile` / `isDomain` | error | reject the capability |
| cycle, missing predecessor, no `usd` root, domain mismatch | error | graph invalid |
| non-string `name` / `docstring` / `style` / `subgraph` | warning | use the default |
| non-string style-map value | warning | ignore the style |
| duplicate capability / style / predecessor | warning | deterministic first-wins or conflict |
| unknown keys, legacy `CapabilityGroups` | ignored | forward-compatible |

Errors reject the offending block or capability; production logs them and
continues best-effort, while the conformance loader fails. Warnings load with a
deterministic interpretation. Unknown keys are ignored so plugin metadata can
evolve. `CapabilityGroups` is no longer a recognized schema key: documentation
grouping is derived from the most specific `isDomain` ancestor, with the
per-capability `subgraph` tag as the fallback for capabilities with no domain.

### Profiles

A **profile** is a capability node tagged with `"isProfile": true`. Profiles
represent named, coherent sets of capabilities for a specific platform or
pipeline target, such as a versioned studio release target or a platform
conformance level.

Profiles participate in the DAG the same way as any other capability. Expressing
profile supersession uses a deprecated edge from the new profile to the old one.
Assuming `studio.vfx.25.11` is declared in the same `Capabilities` block:

```{code-block} json
"studio.vfx.26.08": {
    "predecessors": [
        "usd.geom.mesh",
        { "name": "studio.vfx.25.11", "deprecated": true }
    ],
    "isProfile": true
}
```

This declares that `studio.vfx.26.08` requires `usd.geom.mesh` directly (valid
path) and that `studio.vfx.25.11` is now a superseded predecessor (deprecated
path). Querying `HasPredecessor("studio.vfx.26.08", "usd.geom.mesh")` returns
`DeprecationConflict` because two paths exist — one direct and one through the
deprecated `studio.vfx.25.11`.

### Domains

A **domain** is a capability node tagged with `"isDomain": true`. The flag
defaults to `false`. A domain names the area of USD that a plugin contributes
to, such as `usd` or `usd.geom`. A plugin declares its domain in the same
`Capabilities` block where it declares its other capabilities:

```{code-block} json
"usd.geom": {
    "predecessors": ["usd.core"],
    "isDomain": true
}
```

`GetTypeDomains(type)` reports which domains a type belongs to, even if the
type declares no capabilities of its own:

1. The plugin that defines the type is found via `PlugRegistry`.
2. The domains that plugin declares are collected. Capabilities the type
   implies through `impliesCapabilities` do not contribute.
3. The domain ancestors of each declared domain are added from the DAG.

Each domain is reported with an **order**: the length of the longest chain of
domain nodes from a root to that domain, minus one. Non-domain nodes on the
chain, such as `usd.core`, are not counted. So `usd` has order 0 and
`usd.geom` has order 1. For a vendor taxonomy rooted at `yoyodyne`:

| Domain                  | Predecessors            | Order |
| ----------------------- | ----------------------- | ----- |
| `yoyodyne`              | (root)                  | 0     |
| `yoyodyne.overthruster` | `yoyodyne`              | 1     |
| `yoyodyne.overthruster` | `yoyodyne`, `usd.geom`  | 2     |

```{code-block} python
from pxr import Tf, UsdGeom, UsdProfiles
Reg = UsdProfiles.ProfileRegistry
Reg.GetTypeDomains(Tf.Type.Find(UsdGeom.Cube))
# [("usd", 0), ("usd.geom", 1)]
```

An empty result means the type's plugin declares no domain, or the type is
unknown. There is no implicit fallback to `usd`. `GetPluginDomains(name)`
answers the same question for a plugin by name, and `GetDomains(capability)`
returns the domains among a capability and its ancestors.

Documentation renderers group capabilities by their most specific domain (the
deepest `isDomain` ancestor), falling back to the per-capability `subgraph` tag
when no domain is reached. If a capability belongs to several domains, the
deepest wins; equal-depth ties use the lexicographically first domain.
`GetDomains()` still reports all memberships.

### Capability Versioning

Capabilities can be versioned with a `_vN` suffix (e.g. `usd.physics_v2`).
`_v0` is a versioned form, distinct from the unversioned name.
`ResolveCapability()` selects the highest registered form of the base name:
`_v0` outranks the unversioned form, and any versioned input (`_v0`, `_v1`,
`_v9`) resolves to the highest registered versioned sibling. If no versioned
form exists, the unversioned base is used. `CoversCapabilities()` and
`HasPredecessor()` both resolve tokens before querying the graph.

While a versioned sibling exists, resolving queries cannot address the literal
unversioned node. Direct graph queries (`HasCapability()`,
`GetPredecessors()`, `GetTransitivePredecessors()`) take literal tokens.

(usdProfiles_schema_implied_capabilities)=
## Schema-Implied Capabilities

It is not a requirement that a DCC provides explicit capabilities during usd
export processes, unless there is a reasonable possibility that the schema 
involved might not exist at a second client, and that is considered important
to flag the lack of that schema. USD already guarantees that authored data is
retained even if it is not interpreted by the runtime, so capability
declarations are informative. As such, tools should enforce whatever contract 
they have with users about whether or not capabilities should be provided
during the usd export process.

Rather than requiring DCC tools to hard-code which capabilities each applied
schema implies, API schemas can declare their implications directly in their
`schema.usda` definition via `customData.extraPlugInfo.impliesCapabilities`.
The codegen tool (`usdGenSchema`) propagates this declaration verbatim into the
per-type block of the library's `plugInfo.json`, making it available to the
runtime without any additional registration step.

### Declaring Implications in a Schema

```{code-block} usda
class "ColorSpaceAPI"
(
    inherits = </APISchemaBase>
    customData = {
        string apiSchemaType = "singleApply"
        dictionary extraPlugInfo = {
            string[] impliesCapabilities = ["usd.core.colorspace"]
        }
    }
)
{
}
```

`impliesCapabilities` is a plain string array of capability names, like
`predecessors`. It carries only the capability identity. **The strength of
that capability (`hard`, `soft`, or `enhancement`) is not a property of the
schema, it is a property of how a particular application consumes the
capability**, and is therefore recorded on the consumer's
`UsdProfilesClaimsAPI` rather than at the implication site (see
[Recording Capability Usages](#usdProfiles_using_claimsapi)).

A schema may list any number of capabilities, and the same capability can be
listed by multiple schemas. The runtime can use the union to understand the 
capabilities required to work with the layer. When different claim strengths
are made on the same capability at different points in a layer, the strongest
claim applies.

### Inheritance Through the Schema Hierarchy

Schema authors do **not** re-declare `impliesCapabilities` on derived schemas.
`GetSchemaImpliedCapabilities()` walks the full ancestor chain via
`TfType::GetAllAncestorTypes` and unions declarations from every level. A
schema that inherits from `ColorSpaceAPI` therefore implies
`usd.core.colorspace` automatically.

```{code-block} python
from pxr import Usd, UsdProfiles

t = Usd.SchemaRegistry.GetTypeFromName(Usd.Tokens.ColorSpaceAPI)
caps = UsdProfiles.ProfileRegistry.GetSchemaImpliedCapabilities(t)
# caps == ["usd.core.colorspace"]
```

Results are cached on first call per `TfType`, so the walk and plugin
metadata reads happen only once regardless of how many prims apply the schema.

### Production Capability Seeds

For implied capabilities to be useful, the referenced capabilities must
actually exist in the registry. The `pxr/usd/usd` library seeds the part of
the DAG it owns by including a `Profiles.Capabilities` block alongside the
`Types` block in its `plugInfo.json`:

```{code-block} json
{
    "Plugins": [{
        "Info": {
            "Profiles": {
                "Capabilities": {
                    "usd": {
                        "name": "USD",
                        "docstring": "Root capability for the USD taxonomy.",
                        "style": "core",
                        "subgraph": "Foundation"
                    },
                    "usd.core": {
                        "predecessors": ["usd"],
                        "name": "usd core library",
                        "docstring": "Capabilities introduced by the pxr/usd/usd library.",
                        "style": "core",
                        "subgraph": "Foundation"
                    },
                    "usd.core.colorspace": {
                        "predecessors": ["usd.core"],
                        "name": "Color Space",
                        "docstring": "Color space authoring via UsdColorSpaceAPI / UsdColorSpaceDefinitionAPI.",
                        "style": "core",
                        "subgraph": "Foundation"
                    }
                }
            }
        },
        "Name": "usd",
        "Type": "resource"
    }]
}
```

Downstream libraries follow the same pattern: each library that introduces new
capabilities owns its own `Profiles.Capabilities` block in its `plugInfo.json`.

(usdProfiles_file_format_implied_capabilities)=
### File Format Plugin Implications

File format plugins (`SdfFileFormat`-derived types) can also declare implied
capabilities using the same `impliesCapabilities` key directly in their
`plugInfo.json` type entry. This is the appropriate mechanism for format
plugins that are not USD API schemas and therefore have no `schema.usda` to
annotate.

For example, `usdMtlx` declares that referencing a `.mtlx` layer requires the
`usd.mtlx.fileformat` capability. A standalone `plugInfo.json` document can
carry both the type declaration and its capability seeds:

```{code-block} json
{
    "Plugins": [{
        "Info": {
            "Profiles": {
                "Capabilities": {
                    "usd.mtlx": {
                        "predecessors": ["usd.core"],
                        "name": "usdMtlx library",
                        "docstring": "Capabilities introduced by the pxr/usd/usdMtlx library.",
                        "style": "core",
                        "subgraph": "Foundation"
                    },
                    "usd.mtlx.fileformat": {
                        "predecessors": ["usd.mtlx"],
                        "name": "MaterialX File Format",
                        "docstring": "Support for referencing .mtlx files as USD layers via UsdMtlxFileFormat.",
                        "style": "core",
                        "subgraph": "Foundation"
                    }
                }
            },
            "Types": {
                "UsdMtlxFileFormat": {
                    "bases": ["SdfFileFormat"],
                    "extensions": ["mtlx"],
                    "formatId": "mtlx",
                    "impliesCapabilities": ["usd.mtlx.fileformat"]
                }
            }
        },
        "Name": "usdMtlx",
        "Type": "resource"
    }]
}
```

To query file format implications directly:

```{code-block} python
from pxr import Tf, UsdProfiles, UsdMtlx

t = Tf.Type.FindByName("UsdMtlxFileFormat")
caps = UsdProfiles.ProfileRegistry.GetFileFormatImpliedCapabilities(t)
# caps == ["usd.mtlx.fileformat"]
```

`PopulateCapabilityUsages()` incorporates file format implications
automatically: after traversing the prim namespace for schema-implied
capabilities, it walks the layers contributing to each prim's expanded prim
index (skipping anonymous layers), identifies each layer's file format type,
and unions any declared `impliesCapabilities` with the schema-derived set. Each
implied capability that the user has not already declared a strength for is
written to the prim's `capabilityUsages` metadata at the default strength
`"hard"`. Authored entries are preserved verbatim, so callers can override the
strength of any implied capability by calling `SetCapabilityUsage()` before
`PopulateCapabilityUsages()`.

Note that `UsdMtlx` must be imported to guarantee that `FindByName` can find 
the `UsdMtlxFileFormat` type; if the `UsdMtlx` plugin has not been loaded, the
`Type` will not be resolved and consequently neither will the capability.

(usdProfiles_using_claimsapi)=
## Using ClaimsAPI

Applying the API schema is optional for metadata access. The getters and
setters read and write the registered `profiles` metadata on any prim, following
the same idiom as `UsdClipsAPI`'s clip metadata interface. `Apply()` /
`CanApply()` control schema presence only; they do not gate the metadata API.
A non-applied `ClaimsAPI` object is not a valid schema object (`bool` is false),
but its metadata methods still operate on the wrapped prim.

### Recording Capability Usages

When a DCC tool saves a prim that uses specific USD features, it records the
capabilities used and a degradation class for each:

```{code-block} python
from pxr import Usd, UsdProfiles

stage = Usd.Stage.CreateNew("shot.usda")
prim  = stage.DefinePrim("/Char/Body", "Mesh")
api   = UsdProfiles.ClaimsAPI.Apply(prim)

api.SetCapabilityUsage("usd.geom.mesh",      "hard")
api.SetCapabilityUsage("usd.shading.mtlx",   "hard")
api.SetCapabilityUsage("usd.geom.hairAndFur", "soft")
```

| Degradation class | Meaning |
|---|---|
| `hard` | Load-bearing; a consumer lacking this capability produces incorrect results. |
| `soft` | The prim degrades gracefully if the capability is absent. |
| `enhancement` | Improves quality but its absence is acceptable. |

A class describes what happens when a capability is missing; it does not by
itself decide whether a profile query passes. See [Degradation classes and
query policy](#degradation-classes-and-query-policy) under Querying
Compatibility.

### Auto-populating Capability Usages from Schema Implications

Schemas may author implications where it is desirable to have capabilities
automatically aggregated. This allows the introduction of some automation -
instead of manually calling `SetCapabilityUsage` for every capability, one can
let `PopulateCapabilityUsages()` do the work automatically. It
traverses the entire namespace rooted at the `ClaimsAPI` prim, inspects every
applied API schema on every descendant (including the root itself), and unions
their implied capability names. It also walks the layers contributing to each
prim's expanded prim index (skipping anonymous layers) and unions their file
format implications.

Authored capability usages from the root and every traversed descendant or
prototype are aggregated too. When the same capability is authored at multiple
points, the strongest class wins (`hard` > `soft` > `enhancement`). Authored
claims outrank the implied-only default; a capability with no authored claim
anywhere is written at `"hard"`. Authored entries that are not implied survive.

`impliesCapabilities` is read as an array of strings. A non-array value is
ignored, non-string entries are skipped, and unknown capability tokens are
preserved — they are written at `"hard"` if not authored, and later resolution
treats them as `NoPath`.

Note that there's no need to imply anything that does not need reporting. 
e.g. `UsdCollections` are always available. There is nothing to imply or report.
Right now colorspace information is allowably optional from an implementation 
that is e.g. only concerned with physics. A layer may or may not care about 
reporting that colorspace information is present.

It is important to recognize that Capabilities are not a ground truth 
"algebraic" solve of composition, they are the means by which users may express 
what they intend on behalf of layers they publish.

```{code-block} python
from pxr import Usd, UsdProfiles

stage  = Usd.Stage.Open("shot.usda")
root   = stage.GetPrimAtPath("/Shot")
claims = UsdProfiles.ClaimsAPI.Apply(root)

merged = claims.PopulateCapabilityUsages()
# merged == {"usd.core.colorspace": "hard"}  (if any descendant has ColorSpaceAPI)
```

This is the recommended approach for pipeline post-processes and DCC save
hooks: apply `ClaimsAPI` to the namespace root (typically the shot or asset
prim), then call `PopulateCapabilityUsages()` once after all
other schemas have been applied. The method handles multi-apply schema
instance deduplication automatically — `ColorSpaceDefinitionAPI:foo` and
`ColorSpaceDefinitionAPI:bar` on the same prim each resolve to the same
`TfType` and therefore contribute the capability only once.

```{admonition} Preserves authored usages
:class: note

`PopulateCapabilityUsages()` merges into the existing `capabilityUsages`
dictionary rather than replacing it. Authored entries survive verbatim; only
capabilities that have no authored strength are added, at the default `"hard"`.
Call `SetCapabilityUsage` *before* `PopulateCapabilityUsages` to lock in a
non-default strength for any implied capability.
```

### Declaring Profile Compatibility

A pipeline conformance step declares which profiles the prim satisfies. A
fully compatible declaration (no exceptions) is an unqualified assertion:

```{code-block} python
api.SetProfileCompatible("studio.vfx.26.08")
```

It may be that certain capabilities are present but known to fail a strict
validation check (using the pending UsdValidation extensions for Capabilities
and Profiles), These capabilities may be listed as exceptions via a
deprecation declaration:

```{code-block} python
api.SetProfileCompatibleWithExceptions(
    "studio.mobile.v1",
    ["usd.geom.hairAndFur"])
```

### Querying Compatibility

`IsCompatibleWith()` performs the full compatibility check. It calls
`UsdProfileRegistry::CoversCapabilities()` with the stored capability usages
as the required set and the stored exception list for that profile:

```{code-block} python
PR = UsdProfiles.ProfileRegistry
QS = PR.QueryStatus

status, results = api.IsCompatibleWith("studio.vfx.26.08")

if status == QS.ValidPath:
    print("fully compatible")
elif status == QS.Deprecated:
    print("compatible via a deprecated path only")
elif status == QS.DeprecationConflict:
    print("compatible via both deprecated and non-deprecated paths")
elif status == QS.NoPath:
    print("not compatible, or profile not declared")

# per-capability detail
for r in results:
    print(f"  {r.capability}: {r.status}")
```

`IsCompatibleWith()` returns `QueryStatus.NoPath` immediately if the profile
has not been declared compatible via `SetProfileCompatible` or
`SetProfileCompatibleWithExceptions`, without consulting the registry.

#### Degradation classes and query policy

The degradation class answers a narrow question: *what happens if a consumer
does not support this capability?* It does not by itself decide whether a
profile match passes. The Profiles proposal leaves that choice to policy, and
both readings are valid:

| Framing | Question | Consequence of a missing capability |
|---|---|---|
| **Adversarial** (composition-level) | Can this profile consume everything the prim claims? | Any missing capability is a rejection; the class explains why. |
| **Accommodative** (consumer policy) | What did the prim use, and what can this consumer degrade? | `hard` is a failure; `soft` may warn or substitute; `enhancement` may be informational. |

`IsCompatibleWith()` implements the **strict/adversarial** reading: every
authored capability usage is required, whether it is `hard`, `soft`, or
`enhancement`. It does not silently ignore a capability the prim declared it
used.

The classes remain available through `GetCapabilityUsage()` and
`GetCapabilityUsages()`. A consumer that wants the accommodative reading can
use the strict result to find *which* capabilities are missing, then consult
the usage class to decide whether to reject, warn, substitute, or continue.
`Satisfies()` and `CoversCapabilities()` operate on capability sets and do not
consult classes at all.

`results` is cleared at entry, including when the query returns early with
`NoPath`.

#### Query cheatsheet

| Query | Result |
|---|---|
| `HasPredecessor("profile.25.11", "usd.geom.mesh")` | `ValidPath` |
| `HasPredecessor("profile.26.08", "usd.geom.mesh")` | `DeprecationConflict` |
| `CoversCapabilities("profile.25.11", {"usd.geom.mesh"})` | `ValidPath` |
| `CoversCapabilities("profile.25.11", {"no.such.cap"})` | `NoPath` |
| `CoversCapabilities("no.such.profile", {"usd"})` | `NoPath` |
| `ResolveCapability("usd.physics_v9")` | highest registered `usd.physics_vN` |

```{admonition} Querying Without a Stage
:class: note

`UsdProfileRegistry` static methods (`HasPredecessor`, `CoversCapabilities`,
etc.) can be called without a stage. They query only the global capability
DAG, making them suitable for tooling and validation pipelines that do not
have a scene loaded.
```

(usdProfiles_data_layout)=
## Data Layout

All ClaimsAPI data is stored in the prim's registered `profiles` metadata
field, using two sub-dictionaries:

```{code-block} usda
def Mesh "Body" (
    prepend apiSchemas = ["ClaimsAPI"]
    profiles = {
        dictionary capabilityUsages = {
            token "usd.geom.mesh" = "hard"
            token "usd.shading.mtlx" = "hard"
            token "usd.geom.hairAndFur" = "soft"
        }
        dictionary profileCompatibility = {
            token[] "studio.vfx.26.08" = []
            token[] "studio.mobile.v1" = ["usd.geom.hairAndFur"]
        }
    }
)
{
}
```

Reading the raw dictionary back:

```{code-block} python
info = api.GetProfilesInfo()
# {
#   "capabilityUsages": {
#       "usd.geom.mesh":      "hard",
#       "usd.shading.mtlx":   "hard",
#       "usd.geom.hairAndFur": "soft"
#   },
#   "profileCompatibility": {
#       "studio.vfx.26.08": [],
#       "studio.mobile.v1": ["usd.geom.hairAndFur"]
#   }
# }
```

`GetProfilesInfo()` / `SetProfilesInfo()` expose the full dictionary for bulk
access. The typed accessors (`GetCapabilityUsages`, `GetCompatibleProfiles`,
etc.) read and write the same storage.
