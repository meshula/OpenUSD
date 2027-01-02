# Building and deploying the plugin against the live OpenUSD install

Live OpenUSD prefix: `/Users/domenico/usd-261029` (0.27.2, `PXR_VERSION 2702`).
The CMake project builds a standalone `hdStDynamicTextures` dylib + `plugInfo.json`
resource package against the installed OpenUSD libraries/headers, so the plugin
can be copied into the live prefix and iterated without rebuilding OpenUSD.

## Build

```sh
cd ~/lab/crucible/usd-dynamic-textures
scripts/build.sh
```

What `scripts/build.sh` does:

1. Configures CMake (`Ninja` when available) with `USD_ROOT` (default
   `/Users/domenico/usd-261029`) and Python from the live install.
2. Finds `pxr` via `${USD_ROOT}/pxrConfig.cmake`, enforcing `PXR_VERSION=2702`.
3. Builds a loadable dev layout:
   `build/plugin/usd/hdStDynamicTextures.dylib`
   and `build/plugin/usd/hdStDynamicTextures/resources/plugInfo.json`.
4. Runs `ctest` (`dyntex_plugin_probe`), which loads the build-tree plugin
   through `Plug.Registry` and checks its
   `HdDynamicTextureProbeSceneIndexPlugin` TfType.
5. Runs `cmake --install` into `build/stage` to exercise install layout/RPATH
   rules, then probes the staged package at
   `build/stage/plugin/usd/hdStDynamicTextures.{dylib,resources/plugInfo.json}`.

## Deploy over the live prefix

```sh
scripts/deploy.sh --check
```

This copies:

```text
build/stage/plugin/usd/hdStDynamicTextures.dylib
  -> ~/usd-261029/plugin/usd/hdStDynamicTextures.dylib
build/stage/plugin/usd/hdStDynamicTextures/
  -> ~/usd-261029/plugin/usd/hdStDynamicTextures/
```

and then runs the plugin probe against the deployed copy. `--dry-run` previews.
Override the prefix with `--prefix /path/to/usd` or `USD_ROOT`.

The plugin is built with `@loader_path/../../lib` install RPATH and
`@rpath` install name, matching the layout of existing plugins in
`~/usd-261029/plugin/usd` (e.g. `hdStorm.dylib`).

## Notes for iteration

- The live install's existing `plugin/usd/plugInfo.json` includes
  `*/resources/`, so a copied `hdStDynamicTextures/resources/plugInfo.json` is
  discovered alongside the in-tree plugins.
- Build-tree loads without copying can also use
  `PXR_PLUGINPATH_NAME=build/stage/plugin/usd/hdStDynamicTextures/resources`.
- The copied `pxr/imaging/hdSt` source in this workspace is the contract
  exploration baseline. If contract integration later requires core `hdSt`
  changes, those will need either an upstream/prerelease hook or a separate
  patched-hdSt rebuild strategy; the plugin build here stays out-of-tree so
  discovery/deploy iteration remains fast.
