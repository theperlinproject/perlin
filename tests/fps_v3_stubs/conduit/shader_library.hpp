#pragma once
// Minimal reflection contract for isolated UniformStore regression tests.
#include <cstdint>
#include <string>
#include <vector>
namespace conduit {
    struct uniform_member {
        std::string name;
        uint32_t offset, bytes;
    };
    struct program_info {
        uint32_t uniform_bytes;
        std::vector<uniform_member> uniforms;
    };
}
