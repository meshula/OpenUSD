# Facts

## f-dyntex-pr-to-pixar-topology
- category: workflow
- tags: dyntex,pr,topology,gating
- about: p-dyntex

Restructured p-dyntex topology with child group `g-pr-pixar` ("PR to Pixar: upstream hdSt dynamic texture hooks") under p-dyntex. Tasks: t-pr-scope (done), t-pr-stage (done: patch staged on OpenUSD-video-PR/OpenUSD branch dynamic-texture-hook), t-pr-build (done: ~/usd-video-pr 0.27.2 with tests+usdview in llm-work), t-pr-upstream-tests (pending), t-pr-docs (pending), t-pr-submit (pending blocked by tests/docs); review gate r-pr-pixar. All ph-video tasks (t-video-provider/storm/legacy-compat) and all ph-big-picture tasks (multplane/backplate/procedural-live/upstream) are explicitly blocked by r-pr-pixar, so codecs/downstream features wait for PR-to-Pixar acceptance/disposition; docs/pr-to-pixar.md records scope/evidence/gates. Frontier now t-pr-upstream-tests + t-pr-docs.
