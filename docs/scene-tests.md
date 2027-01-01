# Scene tests

Use a desktop build with embedded Perlite enabled. Complete normal first launch so Perlin can load the resource pack. Close other Perlin instances and keep the game focused for comparable results.

## Frame rate and workers

Desktop installs without saved limits start with Unlimited and VSync off. Existing choices, background limits, minimized-window pacing and explicit mod limits still apply. The CPU optimizations run automatically, including when a cap is set. Check the startup log for the logical CPU count, worker count and foreground settings.

The shared frame pool can use up to eight helpers on 64-bit desktops. With 12 logical processors, a 1,000-actor snapshot can use two helpers plus the caller. A 4,096-actor snapshot can use eight helpers plus the caller. The caller also drains work if helpers are occupied. Fewer than 512 actors take the serial path. The game keeps rendering order, resource access and particle emission on the render thread. Mobile and web keep their existing worker budgets.

## One scene in PowerShell

From the directory containing the rebuilt executable, run

```powershell
$env:PERLIN_SCENE_TEST = "armor32"
$env:PERLIN_SCENE_TEST_WARMUP = "30"
$env:PERLIN_SCENE_TEST_SECONDS = "90"
$env:PERLIN_SCENE_TEST_OUTPUT = "$PWD\armor32.json"
.\Perlin.exe
```

A test opens a fresh seeded Perlite world with world storage disabled, moves the camera automatically, writes JSON and exits. By default the report goes in the Perlin data directory under `benchmarks`. Use an existing directory for custom output. A custom filename is overwritten. The render distance override is temporary. Your selected shader, resolution, FPS cap and VSync still apply.

Close that PowerShell session or remove the variables before normal play.

```powershell
Get-ChildItem Env:PERLIN_SCENE_TEST* | Remove-Item
```

## Presets

Set `PERLIN_SCENE_TEST` to a name in the table, or set the corresponding uppercase switch to `1`, for example `PERLIN_SCENE_TEST_SWARM=1`. Choose one preset. Numeric overrides alone do not launch a client test.

| Name | Requested radius in chunks | Actors | Workload |
|---|---:|---:|---|
| horizon | 64 | 0 | Stationary elevated view of terrain streaming in |
| flight | 64 | 0 | Circular flight at 32 blocks per second with elevation changes |
| stream | 48 | 0 | Continuous travel at 64 blocks per second along X |
| spin | 48 | 0 | 180 degrees per second with changing pitch |
| warp | 32 | 0 | Jump between distant chunk centers every four seconds |
| dive | 32 | 0 | Move above and below terrain through section boundaries |
| storm | 32 | 0 | Low flight with full client rain and thunder levels |
| crowd | 16 | 4,096 | Tiered rows of six mob types |
| swarm | 16 | 10,000 | Moving rings of mobs around a rotating camera |
| items | 16 | 8,192 | Item stacks with varied counts, sprites and glint |
| armor | 16 | 1,536 | Animated players with four armor pieces, shields and swords |
| armor32 | 32 | 1,000 | Animated players with full diamond armor, swords, shields and alternating chestplate glint |
| labels | 16 | 2,048 | Players with distinct names. Keep the HUD visible |
| combined | 64 | 4,096 | Moving terrain, storm, equipment, items and mobs |

The terrain comes from the embedded server. Test actors are local render inputs in the normal entity pass. They use model animation, culling, lighting, equipment and name rendering. They do not send packets, run server AI or participate in gameplay. They are placed relative to the camera above the world to keep the load repeatable. Ordinary actors in the world still follow the normal path. Offscreen and hidden actors can be culled. The separate tracker test below measures simulation updates and snapshot work.

| Environment variable | Default | Accepted values |
|---|---:|---|
| PERLIN_SCENE_TEST_DISTANCE | preset | 2 to 128 chunks, subject to platform and server limits |
| PERLIN_SCENE_TEST_ENTITIES | preset | 0 to 50,000 additional actors |
| PERLIN_SCENE_TEST_SECONDS | 60 | 1 to 3,600 measured seconds |
| PERLIN_SCENE_TEST_WARMUP | 15 | 0 to 600 seconds |
| PERLIN_SCENE_TEST_SEED | 8675309 | 1 to 9223372036854775807 |
| PERLIN_SCENE_TEST_OUTPUT | automatic | JSON file path |
| PERLIN_SCENE_TEST_KEEP_WORLD | unset | Set to 1 to save the world in `benchmarks/scene-world` and start from it next time |

Large radii and tens of thousands of actors can consume several GB. The warmup timer starts after world entry. Generation continues during recording if the world has not settled. Review the actual granted and effective distances, uploaded columns at start and end, and peak pending work. Increase warmup when measuring a stationary fully loaded view. Use a short warmup to study streaming stalls.

## Batch runs

From the source root, substitute the path to the rebuilt client.

```powershell
python tools/run_scene_tests.py .\build\Release\Perlin.exe --scenes armor32 horizon flight swarm combined --repeat 3 --warmup 30 --seconds 90
```

Omit `--scenes` to run all 14. The launcher uses a new process for each run. It clears inherited test selectors in child processes and accepts `--seed`, `--distance`, `--entities` and `--output` (results directory). Each timestamped directory contains one report and log per run plus `summary.csv`. Missing reports, no terrain and zero drawn actors in an actor test count as failures. Check warnings for focus changes, resolution changes, reduced distances and shader readiness.

Compare medians across runs with matching settings and scene loads. The summary reports rendered FPS. Its 1% low is 1000 divided by the mean duration of the slowest 1% of frames. The JSON also retains Perlin's existing average of instantaneous low FPS, generated frame count, displayed FPS, frame times, hitch count and p99. A higher FPS with fewer actors drawn or a shorter effective distance needs investigation.

## Reading the timings

The JSON telemetry and batch CSV report mean elapsed milliseconds per submitted frame during recording. These measurements use the CPU clock unless otherwise noted. The renderer reads existing GPU timing data without waiting for new results. Times may overlap and exclude some work, so adding them will not give frame time.

| Field | What it measures |
|---|---|
| `mean_begin_acquire_ms` | Frame-slot preparation and acquiring the next image, including any waits |
| `mean_selection_ms` | CPU chunk selection, including cave visibility and distance sorting when due |
| `mean_entity_ms` | The entity pass, including tracking, culling and draw preparation |
| `mean_submit_ms` | Flushing upload rings and final graphics submission |
| `mean_present_ms` | Time in the real frame's present call. Offscreen tests have no window to present to |
| `mean_pacing_ms` | End-of-frame pacing including explicit frame limits and window policy |
| `mean_gpu_ms` | Mean available GPU timing readings. A missing value with zero `gpu_samples` means timing was unavailable |
| `frame_workers` | Shared helper pool capacity, excluding the render thread |

For a cap check, compare `vsync`, `max_fps`, pacing and present time. For a GPU check, run the same path with the same camera and actor counts at two resolutions. If frame time tracks resolution, investigate pixel shading, bandwidth and postprocessing first. If it barely changes, compare the CPU stages and use `PERLIN_PROFILE=1` to inspect work outside those stages.

## Standalone tests

Configure the normal project with `-DPERLIN_BUILD_TESTS=ON -DPERLIN_SINGLEPLAYER=ON`. Build the targets in Release. Only small smoke tests run automatically under CTest.

* `perlin_terrain_scene` generates Perlite Bedrock Overworld columns, decorates a central disk, and times client ingestion, connectivity and visibility. The default radius is 64. Set `PERLIN_SCENE_TEST_DISTANCE` from 2 to 96 and `PERLIN_SCENE_TEST_WORKERS` from 1 to 32. The decoration radius defaults to 8, capped at the smaller of 16 and the radius minus 2. Set `PERLIN_SCENE_TEST_DECORATE=0` for raw generation. The standalone seed accepts 0 through 2147483647. Generated and decoded columns are held in memory together.
* `perlin_entity_scene` exercises the real entity tracker with players, mobs, items, falling blocks and stackable actors. Set `PERLIN_SCENE_TEST_ENTITIES` from 1 to 100,000 (default 20,000), `PERLIN_SCENE_TEST_FIELDS` from 0 to 16 (default 4 text fields), and `PERLIN_SCENE_TEST_CHURN` from 0 to 100 (default 5 percent moved and updated per step). Ordinary collision and Riptide are timed separately. Set `PERLIN_SCENE_TEST_WORKERS=0` for a serial snapshot comparison or 1 to 16 to specify the pool size. The default follows the client.
* `perlin_armor_scene` runs native player poses, a MoLang render expression, body transforms and four armor layers on representative generated rigs. The default is 1,000 players. Use `PERLIN_SCENE_TEST_ENTITIES` from 1 to 100,000. This isolates CPU animation and skin transforms from uploading, shading and presenting the scene.
* The three CPU tests accept `PERLIN_SCENE_TEST_STEPS` from 1 to 10,000 (default 120 for terrain and tracker, 180 for armor). They report stage times and checksums. These times exclude presentation and do not measure FPS.
* `render_bench` accepts `PERLIN_SCENE_TEST_ENTITIES` from 0 to 50,000. It submits animated six-part proxy models to the offscreen renderer over a synthetic height field, including CPU fallback when a GPU output slot is unavailable. The program reports the number of poses processed on each path, including warmup. Use the full client presets for resource-pack models and server-generated terrain.

```powershell
$env:PERLIN_SCENE_TEST_DISTANCE = "80"
.\perlin_terrain_scene.exe
$env:PERLIN_SCENE_TEST_ENTITIES = "1000"
.\perlin_armor_scene.exe
$env:PERLIN_SCENE_TEST_ENTITIES = "30000"
.\perlin_entity_scene.exe
$env:PERLIN_SCENE_TEST_ENTITIES = "4096"
.\render_bench.exe .\shaders\perlin_shaders.pack 2 120 0 vulkan -1 256 144
```
