#include "client/systems/renderer/CustomSky.hpp"

#include "client/systems/resources/TexturePack.hpp"
#include "util/Log.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <utility>

namespace perlin::sky {
    namespace {
        constexpr int kMaxSkySide = 5120;
        constexpr int kMaxCubemapSide = 1024;

        void Shrink(Texture& t, const std::string& name, int maxSide = kMaxSkySide, bool grid3x2 = true) {
            int factor = 1;
            while (std::max(t.width, t.height) / factor > maxSide)
                factor++;
            if (grid3x2) {
                for (int f = factor; f < factor * 2; f++)
                    if ((t.width / 3) % f == 0 && (t.height / 2) % f == 0) {
                        factor = f;
                        break;
                    }
            } else {
                for (int f = factor; f < factor * 2; f++)
                    if (t.width % f == 0 && t.height % f == 0) {
                        factor = f;
                        break;
                    }
            }
            if (factor == 1 || t.pixels.size() < static_cast<size_t>(t.width) * t.height * 4)
                return;
            const int w = t.width / factor, h = t.height / factor;
            std::vector<unsigned char> out(static_cast<size_t>(w) * h * 4);
            const size_t srcStride = static_cast<size_t>(t.width) * 4;
            const unsigned char* src = t.pixels.data();
            unsigned char* dst = out.data();
            if (factor == 4) {
                for (int y = 0; y < h; y++) {
                    const unsigned char* r0 = src + static_cast<size_t>(y * 4) * srcStride;
                    for (int x = 0; x < w; x++) {
                        uint32_t r = 0, g = 0, b = 0, a = 0;
                        const unsigned char* row = r0 + static_cast<size_t>(x) * 16;
                        for (int dy = 0; dy < 4; dy++, row += srcStride) {
                            r += row[0] + row[4] + row[8] + row[12];
                            g += row[1] + row[5] + row[9] + row[13];
                            b += row[2] + row[6] + row[10] + row[14];
                            a += row[3] + row[7] + row[11] + row[15];
                        }
                        dst[0] = static_cast<unsigned char>(r >> 4);
                        dst[1] = static_cast<unsigned char>(g >> 4);
                        dst[2] = static_cast<unsigned char>(b >> 4);
                        dst[3] = static_cast<unsigned char>(a >> 4);
                        dst += 4;
                    }
                }
            } else if (factor == 2) {
                for (int y = 0; y < h; y++) {
                    const unsigned char* r0 = src + static_cast<size_t>(y * 2) * srcStride;
                    const unsigned char* r1 = r0 + srcStride;
                    for (int x = 0; x < w; x++) {
                        const size_t ox = static_cast<size_t>(x) * 8;
                        dst[0] = static_cast<unsigned char>((r0[ox] + r0[ox + 4] + r1[ox] + r1[ox + 4]) >> 2);
                        dst[1] = static_cast<unsigned char>(
                            (r0[ox + 1] + r0[ox + 5] + r1[ox + 1] + r1[ox + 5]) >> 2);
                        dst[2] = static_cast<unsigned char>(
                            (r0[ox + 2] + r0[ox + 6] + r1[ox + 2] + r1[ox + 6]) >> 2);
                        dst[3] = static_cast<unsigned char>(
                            (r0[ox + 3] + r0[ox + 7] + r1[ox + 3] + r1[ox + 7]) >> 2);
                        dst += 4;
                    }
                }
            } else {
                const uint32_t n = static_cast<uint32_t>(factor * factor);
                for (int y = 0; y < h; y++) {
                    const unsigned char* r0 = src + static_cast<size_t>(y * factor) * srcStride;
                    for (int x = 0; x < w; x++) {
                        uint32_t r = 0, g = 0, b = 0, a = 0;
                        const unsigned char* row = r0 + static_cast<size_t>(x * factor) * 4;
                        for (int dy = 0; dy < factor; dy++, row += srcStride) {
                            for (int dx = 0; dx < factor; dx++) {
                                r += row[dx * 4];
                                g += row[dx * 4 + 1];
                                b += row[dx * 4 + 2];
                                a += row[dx * 4 + 3];
                            }
                        }
                        dst[0] = static_cast<unsigned char>(r / n);
                        dst[1] = static_cast<unsigned char>(g / n);
                        dst[2] = static_cast<unsigned char>(b / n);
                        dst[3] = static_cast<unsigned char>(a / n);
                        dst += 4;
                    }
                }
            }
            Log("sky", "{}: {}x{} scaled to {}x{}", name, t.width, t.height, w, h);
            t.width = w;
            t.height = h;
            t.pixels = std::move(out);
        }

        Texture HalfSize(const Texture& in) {
            Texture out;
            out.width = std::max(1, in.width / 2);
            out.height = std::max(1, in.height / 2);
            out.pixels.resize(static_cast<size_t>(out.width) * out.height * 4);
            const size_t stride = static_cast<size_t>(in.width) * 4;
            const size_t right = in.width > 1 ? 4 : 0, below = in.height > 1 ? stride : 0;
            constexpr uint32_t everySecond = 0x00FF00FFu, half = 0x00020002u;
            for (int y = 0; y < out.height; y++) {
                const unsigned char* from = in.pixels.data() + static_cast<size_t>(y) * 2 * stride;
                unsigned char* to = out.pixels.data() + static_cast<size_t>(y) * out.width * 4;
                for (int x = 0; x < out.width; x++) {
                    uint32_t low = half, high = half;
                    for (const size_t at : {size_t{0}, right, below, below + right}) {
                        uint32_t pixel;
                        std::memcpy(&pixel, from + static_cast<size_t>(x) * 8 + at, 4);
                        low += pixel & everySecond;
                        high += (pixel >> 8) & everySecond;
                    }
                    const uint32_t mean = ((low >> 2) & everySecond) | (((high >> 2) & everySecond) << 8);
                    std::memcpy(to + static_cast<size_t>(x) * 4, &mean, 4);
                }
            }
            return out;
        }
    }

    std::vector<Texture> WithSmallerLevels(Texture texture) {
        constexpr size_t maxLevels = 12;
        std::vector<Texture> levels;
        levels.push_back(std::move(texture));
        while (levels.size() < maxLevels) {
            const Texture& last = levels.back();
            if ((last.width <= 1 && last.height <= 1) || (last.width / 3) % 2 != 0 ||
                (last.height / 2) % 2 != 0)
                break;
            levels.push_back(HalfSize(last));
        }
        return levels;
    }

    Set Load(const std::vector<std::string>& serverPackDirs) {
        Set set;
        TexturePack& pack = TexturePack::Instance();
        const auto addTexture = [&](Texture&& t) {
            set.textures.push_back(WithSmallerLevels(std::move(t)));
            return static_cast<int>(set.textures.size()) - 1;
        };
        const auto loadCubemap = [&](const std::function<bool(int, Texture&)>& face) {
            std::vector<Texture> faces(6);
            for (int i = 0; i < 6; i++) {
                if (!face(i, faces[i]) || faces[i].width <= 0 || faces[i].height <= 0)
                    return false;
                // Shrink immediately so we never keep all six full-res faces in RAM at once.
                Shrink(faces[i], "cubemap_" + std::to_string(i), kMaxCubemapSide, false);
            }
            Layer l;
            l.cubemap = true;
            l.rotate = false;
            l.blend = Blend::Alpha;
            l.texture = static_cast<int>(set.textures.size());
            for (Texture& f : faces)
                addTexture(std::move(f));
            set.layers.push_back(std::move(l));
            return true;
        };
        const auto cubemapPath = [](int i) {
            return "textures/environment/overworld_cubemap/cubemap_" + std::to_string(i) + ".png";
        };
        for (size_t layer = 0; layer < pack.LayerCount() && set.Empty(); layer++) {
            if (pack.LayerJava(layer)) {
                for (const int world : {0, 1}) {
                    std::vector<Layer>& out = world == 0 ? set.layers : set.endLayers;
                    for (const char* root : {"optifine/sky/world", "mcpatcher/sky/world"}) {
                        if (!out.empty())
                            break;
                        const std::string dir = root + std::to_string(world);
                        int missing = 0;
                        for (int i = 0; i < 1000; i++) {
                            std::string text;
                            if (!pack.LayerReadText(layer, dir + "/sky" + std::to_string(i) + ".properties",
                                                    text)) {
                                if (++missing > 10)
                                    break;
                                continue;
                            }
                            Layer l;
                            std::string error;
                            if (!ParseLayer(text, dir, i, l, error)) {
                                Log("sky", "{}/sky{}.properties: {}", dir, i, error);
                                continue;
                            }
                            Texture t;
                            if (!pack.LayerLoad(layer, l.source, t) || t.width <= 0) {
                                Log("sky", "texture not found: {}", l.source);
                                continue;
                            }
                            Shrink(t, l.source);
                            l.texture = addTexture(std::move(t));
                            out.push_back(std::move(l));
                        }
                        if (world != 0)
                            continue;
                        for (const auto& [name, target] :
                             {std::pair{"sun", &set.sun}, std::pair{"moon_phases", &set.moon}}) {
                            std::string text;
                            if (target->texture >= 0 ||
                                !pack.LayerReadText(layer, dir + "/" + name + ".properties", text))
                                continue;
                            Layer l;
                            std::string error;
                            const std::string withSource =
                                !text.contains("source") ? "source=./" + std::string(name) + ".png\n" + text
                                                         : text;
                            if (!ParseLayer(withSource, dir, 0, l, error)) {
                                Log("sky", "{}/{}.properties: {}", dir, name, error);
                                continue;
                            }
                            Texture t;
                            if (!pack.LayerLoad(layer, l.source, t) || t.width <= 0) {
                                Log("sky", "texture not found: {}", l.source);
                                continue;
                            }
                            target->texture = addTexture(std::move(t));
                            target->blend = l.blend;
                        }
                    }
                }
            } else {
                loadCubemap([&](int i, Texture& out) {
                    return pack.LayerLoad(layer, cubemapPath(i), out);
                });
            }
            if (!set.Empty())
                set.origin = pack.Description();
        }
        for (const std::string& dir : serverPackDirs) {
            if (!set.Empty())
                break;
            if (loadCubemap([&](int i, Texture& out) {
                    return LoadTexture(dir + "/" + cubemapPath(i), out);
                }))
                set.origin = dir;
        }
        if (!set.Empty())
            Log("sky", "custom sky from {}: {} overworld and {} End layer(s){}{}", set.origin,
                set.layers.size(), set.endLayers.size(), set.sun.texture >= 0 ? ", sun" : "",
                set.moon.texture >= 0 ? ", moon" : "");
        return set;
    }

}
