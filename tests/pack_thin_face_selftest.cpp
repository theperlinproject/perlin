#include "client/systems/renderer/gpu/PackConvert.hpp"
#include <cstdio>

using namespace perlin;
using namespace perlin::gpu;

int main() {
    std::vector<Vertex> plate(4);
    const float x[] = {0.0625f, 0.9375f, 0.9375f, 0.0625f};
    const float z[] = {0.0625f, 0.0625f, 0.9375f, 0.9375f};
    for (int i = 0; i < 4; ++i) {
        plate[i].x = x[i];
        plate[i].y = 0.0625f;
        plate[i].z = z[i];
        plate[i].u = x[i];
        plate[i].v = z[i];
    }
    std::vector<QuadInfo> info(1);
    std::vector<uint8_t> out;
    PackConvertContext c;
    const auto read = [&](size_t vertex, size_t offset) {
        uint16_t bits;
        std::memcpy(&bits, out.data() + vertex * kPackVertexBytes + offset, 2);
        return bits;
    };
    ConvertQuads(plate, info, c, out);
    for (size_t i = 0; i < 4; ++i)
        if (read(i, kNormal + 2) != ToHalf(1.0f))
            return 1;
    const uint16_t sign = read(0, kTangent + 6);
    for (auto& v : plate)
        v.u = 1.0f - v.u;
    ConvertQuads(plate, info, c, out);
    if ((sign ^ read(0, kTangent + 6)) != 0x8000)
        return 2;
    std::swap(plate[1], plate[3]); // bottom face, same plane
    ConvertQuads(plate, info, c, out);
    if (read(0, kNormal + 2) != ToHalf(-1.0f))
        return 3;
    // Vertical face at the block centre, where the old heuristic returned +Y.
    for (int i = 0; i < 4; ++i) {
        plate[i].x = 0.5f;
        plate[i].y = x[i];
        plate[i].z = z[i];
        plate[i].u = x[i];
        plate[i].v = z[i];
    }
    ConvertQuads(plate, info, c, out);
    if ((read(0, kNormal) & 0x7fff) != ToHalf(1.0f) || (read(0, kNormal + 2) & 0x7fff) != 0)
        return 4;
    std::puts("pack_thin_face_selftest OK");
}
