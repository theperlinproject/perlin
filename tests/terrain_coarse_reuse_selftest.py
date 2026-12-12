"""Exercise the two-pass visibility protocol independently of a GPU driver."""
from pathlib import Path
import random

root = Path(__file__).resolve().parents[1]
shader = (root / 'src/shaders/slang/programs/terrain_cull.slang').read_text()
renderer = (root / 'src/client/systems/renderer/gpu/terrain/Culling.cpp').read_text()
assert 'kOptReuseCoarse = 32u' in shader and 'kOptReuseCoarse = 32u' in renderer
assert 'occluding && !graphPipeline && !PERLIN_ENV("PERLIN_NO_CULL_COARSE_REUSE")' in renderer
assert shader.index('if (was == kEarlyRejected)') < shader.index('SectionRecord r = records[i];', shader.index('if (was == kEarlyRejected)'))
late = renderer.split('void GpuTerrain::RecordLate', 1)[1]
assert late.index('list.uav_barrier(visibility)') < late.index('list.set_pipeline(cullPipeline)')


def original(history, alive, seen):
    return alive and bool(history), alive and seen and not history, int(alive and seen)


def optimized(history, alive, seen):
    # The early pass marks every previous-visible section (including rejects).
    marker = (2 if alive else 3) if history else 0
    early = marker == 2
    if marker == 3:
        return (early, False, 0), 1
    coarse_checks = int(bool(history)) + int(marker != 2)
    late_alive = marker == 2 or alive
    return (early, late_alive and seen and marker == 0, int(late_alive and seen)), coarse_checks


rng = random.Random(31252)
old_checks = new_checks = 0
for _ in range(250_000):
    history = rng.randrange(2)
    alive = bool(rng.randrange(4))
    seen = bool(rng.randrange(4))
    actual, checks = optimized(history, alive, seen)
    assert actual == original(history, alive, seen)
    old_checks += 1 + history
    new_checks += checks
assert new_checks < old_checks

# Exercise consecutive frames with camera/occluder movement and disabled
# occlusion between them. Mode 0 leaves history untouched in both paths.
history = [0] * 1024
for frame in range(150):
    for i, previous in enumerate(history):
        alive, seen = bool(rng.randrange(3)), bool(rng.randrange(4))
        if frame % 7 == 0:
            continue
        actual, _ = optimized(previous, alive, seen)
        assert actual == original(previous, alive, seen)
        history[i] = actual[2]
print(f'250000 independent and 150 sequential frames of modeled visibility: {old_checks} -> {new_checks} coarse tests in independent cases')
