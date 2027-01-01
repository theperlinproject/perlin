#!/usr/bin/env python3
"""Guard the actual renderer's clear contract, even without a GPU backend."""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[2]
gpu = root / "src/client/systems/renderer/gpu"
recording = (gpu / "passes/StageRecording.cpp").read_text(encoding="utf-8")
post = (gpu / "context/RenderContextRhiPost.cpp").read_text(encoding="utf-8")
effects = (gpu / "passes/PostEffects.cpp").read_text(encoding="utf-8")
world = (gpu / "context/RenderContextRhiWorld.cpp").read_text(encoding="utf-8")
frame = (gpu / "context/RenderContextRhi.cpp").read_text(encoding="utf-8")
frame += (gpu / "passes/Frame.cpp").read_text(encoding="utf-8")
header = (gpu / "context/RenderContextRhi.hpp").read_text(encoding="utf-8")
tuner = (gpu / "device/DeviceTuner.hpp").read_text(encoding="utf-8")


def function(source, name, following):
    body = source.split(name, 1)[1].split(following, 1)[0]
    return " ".join(body.split())


# The full world starts with both attachments cleared, whether it renders
# directly to the swapchain or through the post-processing world target.
direct = function(post, "void RenderContext_rhi::PlanDirectStages(", "void RenderContext_rhi::PlanOverlayStages(")
offscreen = function(post, "void RenderContext_rhi::PlanWorldStages(", "void RenderContext_rhi::PlanBloomStages(")
assert "world.clearColor = world.clearDepth = true;" in direct
assert "opaque.clearColor = opaque.clearDepth = true;" in offscreen

# A clear must take priority over the full-overwrite hint. Verify all actual
# attachment assignments, including MRT and the reversed-Z depth attachment.
desc = function(recording, "RenderContext_rhi::StageDesc(", "void RenderContext_rhi::FuseStages(")
for index in range(3):
    assignments = re.findall(rf"rd\.colors\[{index}\]\.load\s*=\s*([^;]+);", desc)
    wanted = "stage.clearColor ? conduit::load_op::clear : keep"
    if index == 0:
        # Only a stage that the sky covers completely may skip the clear of its one colour image.
        wanted = ("!stage.clearColor ? keep : stage.filled && !target.color1 ? conduit::load_op::dont_care "
                  ": conduit::load_op::clear")
    assert assignments == [wanted], assignments
assert "rd.depth.load = stage.clearDepth ? conduit::load_op::clear : conduit::load_op::load;" in desc
assert "rd.depth.clear_depth = gpu::DepthClearValue(StageReversed(stage));" in desc

# The sky takes the place of the clear only with a compiled pipeline, over the whole target, and never
# after a pass that wrote the depth alone: a pixel with depth but no colour would show an older frame.
sky = (gpu / "passes/Sky.cpp").read_text(encoding="utf-8")
below = function(sky, "void RenderContext_rhi::FillBelowSky(", "void RenderContext_rhi::DrawSky(")
assert "if (terrainPrepass || area.x || area.y || area.w < w || area.h < h) return;" in below
assert below.index("conduit::pipeline_status::ready") < below.index("world->filled = true;")
assert (sky + post + recording + world + frame).count("filled = true") == 1

# A pass containing no draws still performs any requested color clear, and any
# depth clear whose result survives the pass (a discarded depth has no consumer).
run = function(recording, "void RenderContext_rhi::RunStage(", "void RenderContext_rhi::RecordStageDraws(")
assert "if (!draws && !stage.clearColor && (!stage.clearDepth || (stage.discardDepth && !stage.overwrite)))" in run

# The Android screen pass can clear hand depth early only when its output
# pipeline also declares the depth attachment and leaves it untouched.
plan = function(post, "void RenderContext_rhi::PlanPost(", "bool RenderContext_rhi::PlanPackUpscale(")
assert "CanFuseGlesScreen()" in plan and "gpu::ScreenPostOutput(stages.back())" in plan
assert "output.useScreenDepth = output.clearDepth = true;" in plan
assert "views[static_cast<size_t>(output.views.front())].depthFormat = conduit::format::d32_float;" in plan
fullscreen = function(effects, "void RenderContext_rhi::FullscreenPass(", "void RenderContext_rhi::RecordBloom(")
assert "!gpu::PostOutputView(view)" in fullscreen
assert "Base(program, false, false, conduit::compare_op::always)" in fullscreen
split = function(post, "void RenderContext_rhi::SplitOverlayStages(", "void RenderContext_rhi::PlanDirectFrame(")
assert "gpu::ScreenPostOutput(s) && views[static_cast<size_t>(s.views.front())].draws.empty()) continue;" in split

# Mod layers must still observe the scene before the hand. A layer published
# during recording closes the shared pass and forces a normal overlay clear.
overlay = function(recording, "size_t RenderContext_rhi::TryFuseScreenOverlay(",
                   "bool RenderContext_rhi::RecordParallelDraws(")
assert "gpu::CanShareGlesDepth(" in overlay
assert overlay.index("RecordStageViews(list, base);") < overlay.index("gpu::ModStage::UnderHud")
assert overlay.index("gpu::ModStage::UnderHud") < overlay.index("cmd.end_rendering();") < \
    overlay.index("RunStage(list, overlay);") < overlay.index("return 1;") < \
    overlay.index("list.set_pipeline(overlayDepthReset);") < overlay.index("RecordStageViews(list, following[i]);")

# A terrain probe or surface bake before the direct world must not force a
# separate HUD encoder. Consume exactly the overlays that were recorded.
loop = function(frame, "const bool directMetal =", 'features.Mark(*list, "mods_overlay");')
assert "stageIndex == 0" not in loop
assert "stageIndex += overlays;" in loop
assert "gpu::ScreenOverlayCount(following, api)" in overlay
assert "auto desc = StageDesc(base);" in overlay
assert "if (needsReset && !EnsureOverlayDepthReset(base.target.colorFormat)) return 0;" in overlay
assert overlay.index("!EnsureOverlayDepthReset(") < overlay.index("list.begin_rendering(desc);")
assert "list.set_scissor(resets[i]);" in overlay

# Preserve full D32 precision for both projections, even on uncached frames.
views = function(recording, "void RenderContext_rhi::RecordStageViews(", "bool RenderContext_rhi::EnsureOverlayDepthReset(")
assert "static_cast<float>(vd.h), 0.0f, 1.0f" in views
assert "splitDepthRange" not in recording
reset = function(recording, "bool RenderContext_rhi::EnsureOverlayDepthReset(", "size_t RenderContext_rhi::TryFuseScreenOverlay(")
assert "return float4(positions[id], 0.0f, 1.0f);" in reset
assert "desc.depth_format = conduit::format::d32_float;" in reset
assert "desc.depth_stencil.depth_compare = conduit::compare_op::always;" in reset
assert "desc.blend.targets[0].write_mask = conduit::color_mask::none;" in reset

# The occlusion split must preserve the clear in the first pass and load the
# attachments in the continuation, and parallel recording must clear once.
split = function(world, "bool RenderContext_rhi::SplitForOcclusion(", "static bool CanAllocateTerrainImages(")
assert "std::ranges::find(stage.views, early)" in split
assert "Stage rest = stage;" in split
assert "rest.views.insert(rest.views.begin(), View::WorldLate);" in split
assert "rest.clearColor = rest.clearDepth = false;" in split
# During a capture, both opaque passes must finish on the cache attachment.
# The sky belongs to the resolved world and must never leak into the cache.
capture = function(world, "bool RenderContext_rhi::CaptureTerrain(", "bool RenderContext_rhi::DrawCachedTerrainSurface(")
assert "std::ranges::all_of(late, ready)" in capture
assert "stage.target = surfaceCache.target;" in capture
assert "stage.views = {View::TerrainSurface};" in capture
opaque = function(world, "const bool late = gpuCullFrame && terrain.Occluding();", "DrawSky(true, !depthSky);")
assert opaque.index("View::WorldLate, true)") < opaque.index("captured = CaptureTerrain(")
assert "SplitForOcclusion(captured ? View::TerrainSurface : View::World)" in opaque
assert "skyView = late && !captured ? View::WorldLate : View::World;" in opaque
assert "terrain.RecordLate(*list, passDepth);" in frame
# Spectators cannot rely on connectivity or a previous view inside solid
# terrain. Only the stock D3D12 current-frame depth test may stay active.
assert "caveCulling = caveCullingEnabled && !spectatorCullGrace;" in frame
assert "softwareRayTracing || spectatorCullGrace" in world
assert "currentDepth = dx12 && !pack && !packActive && !javaActive && !softwareRayTracing" in world
assert "(!spectatorCullGrace || currentDepth)" in world
parallel = function(recording, "bool RenderContext_rhi::RecordParallelDraws(", "bool RenderContext_rhi::RecordParallelStages(")
assert "const auto rd = StageDesc(stage);" in parallel
assert "if (i) pass.colors[c].load = conduit::load_op::load;" in parallel
assert "if (i) pass.depth.load = conduit::load_op::load;" in parallel

# No cached tuning decision or optional screen draw can turn off the world
# clear. Depth trials must preserve the same attachment contract.
for name in ("worldFillFrame", "fillClear", "DrawBackgroundFill", "Tunable::WorldFill"):
    assert name not in post + recording + world + frame + header + tuner, name
# D3D12 stock trials require timestamps, no occlusion split, and single-pass fallback.
world = " ".join(world.split())
gate = function(world, "const bool stockD3D =", "const bool supported =")
for condition in ("gpu.Api() == conduit::api::d3d12", "!nativeRay", "!packActive",
                  "!features.On(gpu::GpuFeatures::Occlusion)", "gpu.Caps().features.timestamp_queries",
                  "!frame.frameGenRequested"):
    assert condition in gate
assert "const bool softwareRaster = adapter.type == conduit::adapter_type::cpu;" in world
assert "supported, !stockD3D && !softwareRaster && !gpu::GpuFeatures::TileBased(profile)" in world
assert '!PERLIN_ENV("PERLIN_NO_TERRAIN_PREPASS")' in function(world, "const bool supported =", "const bool canMeasure =")
assert "gpu::SafeModeLevel().load() == 0" in function(world, "const bool supported =", "const bool canMeasure =")
assert re.search(r"const bool nativeRay =\s*softwareRayTracing && \(gpu\.Api\(\) == conduit::api::d3d12 \|\| gpu\.Api\(\) == conduit::api::vulkan\);", world)
assert re.search(r"const bool supported = .*?\(nativeRay \|\| stockD3D \|\| \(gpu\.Api\(\) == conduit::api::vulkan && !packActive\)\) &&\s*!javaActive && !PackRunning\(\)", world)
assert "const bool canMeasure = supported &&" in " ".join(world.split())
print("world_clear_selftest: direct, offscreen, empty, split and parallel clear contracts OK")
