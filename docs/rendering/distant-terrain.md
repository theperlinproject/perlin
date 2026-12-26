# Distant Terrain

In **Video → World & Camera**, enable **Distant Terrain**. Set **Render Distance** to the farthest terrain you want to see, up to 2,048 chunks. **Full Detail Distance** controls the nearby blocks. In the standard singleplayer Overworld on desktop, the full-detail radius is at least 40 chunks unless Render Distance is lower. The larger radius uses more CPU and memory.

In a standard Perlite Overworld, workers sample the saved seed's terrain splines and climate table even where you have never travelled. The first preview rings (up to four blocks per sample) interpolate the same density grid as the chunk generator, stopping at the first exposed surface. Coarser rings use the terrain splines and limit steep jumps between neighboring samples across tile boundaries. The preview estimates the coast, biome and tree cover. It never writes chunks or simulates entities. Full chunks replace the estimate as they arrive. Structures, player edits, caves and individual trees can differ until those chunks load.

On multiplayer servers and in other dimensions the client uses only terrain received during the session. A remote server may use a different generator or hide its seed.

The settings persist. The terrain cache lives in memory for the current world and is cleared when you turn the feature off or leave the world. Older areas can drop out of the cache on long journeys.

## Renderer checks

For a server without a seed preview the mesh worker keeps skylit faces and the first 24 blocks of exposed surfaces underneath for the closest ring and samples one surface per block. The exterior cache holds up to 96 MiB of face data. Chunks with more than 2,048 retained faces and evicted entries use the surface grid. The grid preserves the most common material when combining four samples and repeats textures at block scale. Small objects and overhangs can disappear as the grid becomes coarser.

Local previews use the active pack's block textures and biome tints. Walls repeat side textures vertically. While distant tiles are resident, the terrain sampler keeps at least a 4 × 4 texture pattern where the source permits it. This preserves detail but can introduce shimmer in motion on surfaces smaller than a pixel.

For a local preview the mesh worker skips the exterior copy. The renderer removes faces pointing away from the entire camera chunk and clips shared walls to the height of the adjacent column. Open boundaries keep a skirt so neighboring detail levels meet.

The render thread excludes columns with a visible full-detail mesh and selects from nine levels, with up to 512 cached tiles per level and 512 visible tiles in total (1,024 for desktop seed previews). Each 32 × 32 tile covers two chunks per side at the finest level and 512 at the coarsest. The largest cells cover 16 × 16 chunks.

With tests enabled, run the following filters from the build directory.

```sh
./perlin_renderer_tests --gtest_filter='DistantTerrain*.*'
./perlin_gpu_tests --gtest_filter='ChunkMeshStoreGpu.*'
PERLIN_TEST_GPU=metal ./perlin_gpu_context_tests --gtest_filter='GpuContextTest.DistantTerrain*'
```

Choose the available GPU backend for the last test. It checks pixels at 1,792 chunks and verifies that the old terrain disappears after a teleport.
