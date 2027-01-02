# Facts

## f-dyntex-plugin-build-live-prefix
- category: workflow
- tags: dyntex,build,deploy
- about: p-dyntex

Out-of-tree CMake plugin build targets live OpenUSD 0.27.2 at /Users/domenico/usd-261029 (PXR_VERSION 2702 enforced). `scripts/build.sh` builds `hdStDynamicTextures.dylib` + plugInfo resource package, runs build-tree and staged-install Plug probes, and `scripts/deploy.sh` copies the package into `plugin/usd/hdStDynamicTextures*` over the live prefix; verified load through Plug.Registry with `HdDynamicTextureProbeSceneIndexPlugin` TfType registration and `@loader_path/../../lib` RPATH. Deployed baseline probe plugin currently lives in the live prefix.

## f-dyntex-plugin-build-live-prefix-needs-opengl
- category: solution
- tags: dyntex,cmake,openusd
- about: p-dyntex

Installed OpenUSD 0.27.2 pxrTargets.cmake references imported OpenGL::GL via garch, so out-of-tree consumers of pxrConfig.cmake must call `find_package(OpenGL REQUIRED)` before `find_package(pxr CONFIG REQUIRED)`. Build/dev staging (/`build/plugin/usd`) and install staging (/`build/stage/plugin/usd`) are kept separate so CMake install_name_tool RPATH rewriting does not modify build artifacts in place.
