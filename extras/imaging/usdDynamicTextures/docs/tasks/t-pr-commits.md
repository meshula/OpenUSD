# Structure PR into cherry-pickable commits and refresh docs/patch

## Goal
Arrange the PR branch into a clean sequence of commits: generic hooks/docs
(existing), generic hook tests, procedural provider, default integration,
sample/usdview confirmation tests. Keep optional vertical commits separable so
Pixar can cherry-pick hooks alone or include the confirmation vertical.

## Exit
Commit series on dynamic-texture-hook is ordered and documented; patch/docs
match HEAD; working tree clean; t-pr-submit unblocked.

## Done
Commit series on `dynamic-texture-hook` (base `c90657089`):
1. `dd1e94b91` hooks/docs
2. `745659f99` generic hook tests
3. `7892a64fe` procedural SMPTE/timecode provider + test
4. `e57fc2be2` default RenderDelegate install + tests/docs
5. `1009307cf` usdview sample + testusdview CTest
Full patch `patches/hdst-dynamic-texture-hooks.patch` regenerated from PR repo
diff against `c90657089` (18 files, +2176/-19); working tree clean; branch
ahead of `origin/dynamic-texture-hook` by 3 commits (not pushed). All three
targeted CTests pass in `~/usd-video-pr/build/OpenUSD`.
