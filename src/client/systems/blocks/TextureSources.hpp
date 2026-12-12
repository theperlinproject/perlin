#pragma once
#include "client/systems/blocks/BlockLibrary.hpp"
#include <unordered_map>

namespace perlin::block_textures {
    std::vector<std::string> BlockTextureCandidates(std::string stem, bool fancy);
    std::unordered_map<std::string, Texture>& PrefetchCache();

}
