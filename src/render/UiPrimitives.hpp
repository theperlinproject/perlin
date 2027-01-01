#pragma once
#include <cstdint>

namespace perlin {
    struct UiVertex {
        float x, y, z;
        uint32_t abgr;
        float u, v;
    };
    static_assert(sizeof(UiVertex) == 24);

    struct ParticleInstance {
        float positions[4][3];
        uint32_t abgr;
        float uv[4]; // u0,v0,u1,v1

        // Match the instanced shader when packs, shadows or small batches
        // require expanded vertices. Keep the intermediate rounded to float.
        void ExpandCorners(float (&out)[4][3]) const {
            const volatile float product = positions[3][0] * positions[3][1];
            const float size = product + positions[3][2];
            for (unsigned j = 0; j < 3; ++j) {
                const float right = positions[1][j] * size;
                const float up = positions[2][j] * size;
                const float leftEdge = positions[0][j] - right;
                const float rightEdge = positions[0][j] + right;
                out[0][j] = leftEdge - up;
                out[1][j] = rightEdge - up;
                out[2][j] = rightEdge + up;
                out[3][j] = leftEdge + up;
            }
        }

        void ExpandCorner(unsigned i, float (&out)[3]) const {
            const volatile float product = positions[3][0] * positions[3][1];
            const float size = product + positions[3][2];
            for (unsigned j = 0; j < 3; ++j) {
                const float right = positions[1][j] * size;
                const float up = positions[2][j] * size;
                const float side = (i == 1 || i == 2) ? positions[0][j] + right : positions[0][j] - right;
                out[j] = i < 2 ? side - up : side + up;
            }
        }
    };
    static_assert(sizeof(ParticleInstance) == 68);
    struct ParticleQuadInstance {
        ParticleInstance geometry;
        int8_t blockLight, skyLight;
    };

    // A part of a texture, in texture coordinates.
    struct SheetPiece {
        float u0, v0, u1, v1;
    };

    // HudDoll: the HUD paper doll, composited right after the HUD (Gui) as part of it. Debug: the F3 debug
    // screen, drawn over the HUD and its paper doll. Doll (the inventory player preview) stays above the GUI
    // it belongs to.
    enum class UiLayer : uint8_t { World, WorldLate, Hand, Gui, Doll, Top, Export, HudDoll, Debug };

}
