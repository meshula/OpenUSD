# Install procedural texture resolver by default in hdSt Storm

## Goal
Make the upstream PR's confirmation vertical work out-of-box after merge/build:
HdStRenderDelegate installs the built-in procedural resolver on its session
resource registry when no resolver is already installed, while still allowing
hosts/tests to override or clear it.

## Exit
Stock hdSt Storm/usdview/udrecord sessions claim `proc-smpte://` paths and
render/update the texture; generic resolver-default tests remain valid; tests
and docs updated.

## Done
`HdStRenderDelegate::SetDrivers` installs `HdStCreateProcTextureResolver()` on
its session `HdStResourceRegistry` when no resolver is set and
`HDST_ENABLE_PROC_TEXTURE_RESOLVER` is true (default). Direct registry still
defaults null; hosts can override/clear. Provider docs/CHANGELOG updated and
`testHdStProcTextureResolver` / `testHdStDynamicTextureHooks` updated; commit
`e57fc2be2`.
