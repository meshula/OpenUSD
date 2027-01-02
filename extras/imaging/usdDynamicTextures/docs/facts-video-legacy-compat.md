# Facts

## f-dyntex-video-legacy-compat-done
- category: architecture
- tags: dyntex,video,legacy,backplate,storm
- about: t-video-legacy-compat

Completed t-video-legacy-compat. Stock UsdUVTexture and plain RGB UsdGeomBackPlateAPI.image play video through generic resolver/FileVideoProvider without fork schema or hdsi/BackPlate edits. Adapter resolver logs diagnostic TF_WARN when a provider claims but fails to open (SourceOpenFailed), while unknown/static paths stay silent. Added live shader resource compatibility patch patches/hdst-backplate-displacement-swizzle.patch to backPlateSurface.glslfx (scalar HdTextureLod_displacement accessor no longer uses .r); applied live source + ~/usd-261029 installed resource. Added testdata/backplate_video_sample.usda + scripts/test_video_backplate.py; live testusdview results HOST_BRIDGE_BACKPLATE_OK colored=1547 changed=4833 and HOST_BRIDGE_USDVIEW_OK changed=22185 colored=1960. Extended dyntex_video_storm_smoke to 85 checks: legacy plain/file:///query/static/unknown/missing/case extension resolution, Storm plain legacy .mov UsdUVTexture render, Storm RGB BackPlate render (visible frame0, generation+1 at frame8, AOV diff, leases released). build.sh 9/9 pass; deployed plugin+headers; docs docs/legacy-video-compat.md.
