# Write upstream API docs and PR description

## Goal
Document each new generic hook's purpose, lifecycle/threading contract, default fallback behavior, and test plan in OpenUSD headers/docs and the PR description; include minimal reproduction/evidence without project-specific video/backplate scope.

## Exit
PR description + API comments ready; reviewers can understand why hooks are generic and opt-in.

## Done
- Added full Doxygen/API docs and lifecycle/threading/default-behavior notes in
  OpenUSD headers: `dynamicTextureResolver.h`,
  `dynamicUvTextureImplementation.h`, `dynamicUvTextureObject.h`,
  `resourceRegistry.h`.
- Clarified default/fallback/opt-in comments at dispatch sites:
  `materialNetwork.cpp`, `textureObjectRegistry.cpp`, `renderDelegate.cpp`.
- Added `CHANGELOG.md` Hydra entry under `[27.02.0] - TBD`.
- Wrote `docs/pr-to-pixar-pr-description.md` (title, summary, motivation,
  API lifecycle/threading, defaults/backwards compatibility, test plan,
  out-of-scope exclusions).
- Staged all PR repo changes (11 files, +254/-19) and regenerated
  `patches/hdst-dynamic-texture-hooks.patch` from `git diff --cached`.
- Removed untracked `build_scripts/__pycache__/` from the PR repo.
