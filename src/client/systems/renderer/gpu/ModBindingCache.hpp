#pragma once

#include <array>
#include <cstdint>

namespace perlin::gpu {
    // A command list's graphics state is valid only within one pass. A pipeline
    // switch can change layouts, so invalidate the dependent bindings as well.
    class ModBindingCache {
    public:
        void Reset() {
            *this = {};
        }

        bool Pipeline(uint32_t handle) {
            if (pipeline == handle)
                return false;
            Reset();
            pipeline = handle;
            return true;
        }
        bool Uniform(uint32_t handle, uint32_t offset) {
            return Change(uniform, {handle, offset});
        }
        bool Textures(uint32_t handle) {
            return Change(textures, {handle, 0});
        }
        bool Storage(uint32_t handle) {
            return Change(storage, {handle, 0});
        }
        bool Vertex(uint32_t slot, uint32_t handle, uint64_t offset) {
            return Change(vertices[slot], {handle, offset});
        }
        bool Index(uint32_t handle, uint64_t offset, bool wide) {
            if (index == Binding{handle, offset} && indexWide == wide)
                return false;
            index = {handle, offset};
            indexWide = wide;
            return true;
        }

    private:
        struct Binding {
            uint32_t handle = 0;
            uint64_t offset = 0;
            bool operator==(const Binding&) const = default;
        };
        static bool Change(Binding& current, Binding next) {
            if (current == next)
                return false;
            current = next;
            return true;
        }
        uint32_t pipeline = 0;
        Binding uniform, textures, storage, index;
        std::array<Binding, 8> vertices{};
        bool indexWide = false;
    };
}
