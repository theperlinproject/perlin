#!/usr/bin/env python3
"""Guard the actual renderer's clear contract, even without a GPU backend."""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[1]
gpu = root / "src/client/systems/renderer/gpu"
recording = (gpu / "passes/StageRecording.cpp").read_text(encoding="utf-8")
post = (gpu / "RenderContext_rhi_post.cpp").read_text(encoding="utf-8")
world = (gpu / "RenderContext_rhi_world.cpp").read_text(encoding="utf-8")
frame = (gpu / "RenderContext_rhi.cpp").read_text(encoding="utf-8")
frame += (gpu / "passes/Frame.cpp").read_text(encoding="utf-8")
header = (gpu / "RenderContext_rhi.hpp").read_text(encoding="utf-8")
tuner = (gpu / "DeviceTuner.hpp").read_text(encoding="utf-8")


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
    assert assignments == ["stage.clearColor ? conduit::load_op::clear : keep"], assignments
assert "rd.depth.load = stage.clearDepth ? conduit::load_op::clear : conduit::load_op::load;" in desc
assert "rd.depth.clear_depth = gpu::DepthClearValue(StageReversed(stage));" in desc

# A pass containing no draws still performs any requested clears.
run = function(recording, "void RenderContext_rhi::RunStage(", "void RenderContext_rhi::RecordStageDraws(")
assert "if (!draws && !stage.clearColor && !stage.clearDepth)" in run

# The occlusion split must preserve the clear in the first pass and load the
# attachments in the continuation, and parallel recording must clear once.
assert "rest.clearColor = rest.clearDepth = false;" in world
parallel = function(recording, "bool RenderContext_rhi::RecordParallelDraws(", "bool RenderContext_rhi::RecordParallelStages(")
assert "const auto rd = StageDesc(stage);" in parallel
assert "if (i) pass.colors[c].load = conduit::load_op::load;" in parallel
assert "if (i) pass.depth.load = conduit::load_op::load;" in parallel

# No cached tuning decision or optional screen draw can turn off the world
# clear. The experimental prepass is limited to the tested stock Vulkan path.
for name in ("worldFillFrame", "fillClear", "DrawBackgroundFill", "Tunable::WorldFill"):
    assert name not in post + recording + world + frame + header + tuner, name
assert re.search(r"const bool supported = gpu\.Api\(\) == conduit::api::vulkan && !javaActive && !packActive &&\s*!PackRunning\(\)", world)
assert "const bool canMeasure = supported &&" in " ".join(world.split())
print("world_clear_selftest: direct, offscreen, empty, split and parallel clear contracts OK")
