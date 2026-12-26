# Distant Terrain

In **Video → World & Camera**, enable **Distant Terrain**. Set **Render Distance** to the farthest terrain you want to see, up to 2,048 chunks. **Full Detail Distance** controls the nearby blocks and the chunk radius requested from the server. Try 8 chunks of full detail and 128 chunks of distant terrain before extending the horizon.

The client builds a simplified surface as you explore. To see the effect, travel away from a recognizable hill and look back. Increasing the distance leaves unexplored areas empty. Faraway structures and cliffs lose detail, and changes outside the loaded area appear when you revisit them.

The settings persist. The terrain cache lives in memory for the current world and is cleared when you turn the feature off or leave the world. Older areas can drop out of the cache on long journeys.

## Renderer checks

The mesh worker keeps skylit faces and the first 24 blocks of exposed surfaces underneath for the closest ring and samples one surface per block. The exterior cache holds up to 96 MiB of face data. Chunks with more than 2,048 retained faces and evicted entries use the surface grid. The grid preserves the most common material when combining four samples and repeats textures at block scale. Small objects and overhangs can disappear as the grid becomes coarser.

The render thread excludes the full-detail region and selects from nine levels, with up to 512 cached tiles per level and 512 visible tiles in total. Each 32 × 32 tile covers two chunks per side at the finest level and 512 at the coarsest. The largest cells cover 16 × 16 chunks.

With tests enabled, run the following filters from the build directory.

```sh
./perlin_renderer_tests --gtest_filter='DistantTerrain*.*'
./perlin_gpu_tests --gtest_filter='ChunkMeshStoreGpu.*'
PERLIN_TEST_GPU=metal ./perlin_gpu_context_tests --gtest_filter='GpuContextTest.DistantTerrain*'
```

Choose the available GPU backend for the last test. It checks pixels at 1,792 chunks and verifies that the old terrain disappears after a teleport.
