# Distant Terrain

In **Video → World & Camera**, enable **Distant Terrain**. Set **Render Distance** to the farthest terrain you want to see, up to 2,048 chunks. **Full Detail Distance** controls the nearby blocks and the chunk radius requested from the server. Try 8 chunks of full detail and 128 chunks of distant terrain before extending the horizon.

The client builds a simplified surface as you explore. To see the effect, travel away from a recognizable hill and look back. Increasing the distance leaves unexplored areas empty. Faraway structures and cliffs lose detail, and changes outside the loaded area appear when you revisit them.

The settings persist. The terrain cache lives in memory for the current world and is cleared when you turn the feature off or leave the world. Older areas can drop out of the cache on long journeys.

## Renderer checks

The mesh worker samples upward-facing surfaces. The render thread updates nine levels of detail, with up to 1,536 cached tiles per level and 512 visible tiles in total. Near the camera, the selection excludes the full-detail region. Further away, each sample can cover up to 64 × 64 chunks.

With tests enabled, run the following filters from the build directory.

```sh
./perlin_renderer_tests --gtest_filter='DistantTerrain*.*'
./perlin_gpu_tests --gtest_filter='ChunkMeshStoreGpu.*'
PERLIN_TEST_GPU=metal ./perlin_gpu_context_tests --gtest_filter='GpuContextTest.DistantTerrain*'
```

Choose the available GPU backend for the last test. It checks pixels at 1,792 chunks and verifies that the old terrain disappears after a teleport.
