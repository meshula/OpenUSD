# Map stock hdSt 0.27.2 texture lifecycle, material dispatch, and Hgi zero-copy capabilities

## Goal
Document exact stock extension points and missing hooks: HdStDynamicUvTextureImplementation/Object, HdSt_TextureObjectRegistry, HdStMaterialNetwork asset dispatch, HdStDynamicUvSubtextureIdentifier, Hgi texture creation/external-handle capabilities, render commit ordering, and relevant tests.

## Scope
Copied `pxr/imaging/hdSt` and installed/public OpenUSD 0.27.2 headers; reference only for fork additions.

## Deliverable
Baseline map appended to `docs/dynamic-texture-contract.md` and task notes; identify minimal upstream hook set.

## Exit
Implementation tasks have concrete file/API targets and a realistic test entry point in the copied hdSt tree.
