#pragma once
#include "client/systems/renderer/gpu/GpuCore.hpp"

namespace perlin::gpu::upload {
    constexpr uint64_t kMinAsyncBytes = 256ull << 10;
    uint64_t AlignUp(uint64_t v, uint64_t a);
    bool TransferReadState(conduit::state s);
    uint32_t TextureSlices(const conduit::texture_desc& desc, uint32_t mip);
    bool AlignedRegion(uint32_t origin, uint32_t n, uint32_t full, uint64_t step);

}
