#pragma once
#include "client/systems/renderer/gpu/device/GpuCore.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace perlin::gpu {

    // Leaves out the faces of the terrain that other terrain hides, see terrain_faces.slang.
    class TerrainFaces {
    public:
        struct Page {
            conduit::buffer_handle vertices;
            uint32_t vertexBytes = 0, faces = 0;
            bool operator==(const Page&) const = default;
        };
        struct Bucket {
            uint32_t page = 0, faces = 0, commandBase = 0, commands = 0;
            bool operator==(const Bucket&) const = default;
        };
        // What terrain_cull wrote for this frame.
        struct Sections {
            conduit::buffer_handle early, late, counts, hiz;
            uint32_t nearCommands = 0; // where the commands of near sections start, 0 without them
            bool localIndices = false;
            bool operator==(const Sections&) const = default;
        };
        struct View {
            glm::mat4 clipFromRelative{1.0f};
            glm::vec3 camera{}, cameraRest{};
            uint32_t width = 0, height = 0, hizLevels = 0;
            std::array<uint32_t, 16> hizOffsets{};
        };

        bool Init(Gpu& gpu);
        void Shutdown();
        bool Prepare(std::span<const Page> pages, std::span<const Bucket> buckets, const Sections& sections);
        void RecordEarly(conduit::command_list& list, const View& view);
        // After the depth of the early faces is in the pyramid, if there is one.
        void RecordLate(conduit::command_list& list, bool hizValid);

        conduit::buffer_handle Commands() const {
            return draws;
        }
        conduit::buffer_handle Indices() const {
            return indices;
        }
        static uint64_t CommandOffset(uint32_t bucket, bool late);

    private:
        struct PageState {
            Page page;
            conduit::bind_group_handle group;
            uint32_t groupBase = 0, groupLimit = 0;
        };
        bool Layout();
        void Split(conduit::command_list& list, bool late);
        void Test(conduit::command_list& list, uint32_t mode, bool hizValid);
        void DropGroups();

        Gpu* gpu = nullptr;
        conduit::shader_handle shader;
        conduit::bind_layout_handle layout, pageLayout;
        conduit::pipeline_layout_handle pipelineLayout;
        conduit::pipeline_handle pipeline;
        std::vector<conduit::buffer_handle> paramBuffers;
        std::vector<uint8_t*> paramMaps;
        std::vector<conduit::bind_group_handle> frameGroups;
        conduit::buffer_handle groups, dispatches, draws, indices, bucketIndices, shown;
        uint64_t groupBytes = 0, dispatchBytes = 0, drawBytes = 0, indexBytes = 0, bucketBytes = 0,
                 shownBytes = 0;
        std::vector<PageState> pages;
        std::vector<Bucket> buckets;
        Sections sections;
    };
}
