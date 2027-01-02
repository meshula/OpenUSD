# Build OpenUSD distro with tests/usdview in llm-work to ~/usd-video-pr

## Goal
Build OpenUSD 0.27.2 from the staged PR branch using the llm-work conda Python 3.11 env with `PXR_BUILD_TESTS=ON` to `/Users/domenico/usd-video-pr`.

## Done
Built with `build_usd.py`; `~/usd-video-pr` has 0.27.2 libs/headers/tools + 1,726 CTests; Python import verified; hook symbol/header present; usdview rebuild completed after PySide6/PyOpenGL env update.
