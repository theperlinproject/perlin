#include "client/ui/draw/SceneView.hpp"
#include "client/systems/text/McFont.hpp"
#include <cmath>
#include <iostream>
#include <vector>
using namespace perlin::ui;
using namespace perlin::ui::draw;
struct Textures : TextureSource {
    int scale = 1;
    TexInfo Get(const std::string&) override {
        return {1, 256, 256};
    }
    int Device() const override {
        return scale;
    }
};
static bool approxEqual(float a, float b) {
    return std::abs(a - b) < .0002f;
}
static std::vector<perlin::UiVertex> geometry(SceneNode label, Textures& tex) {
    Scene scene;
    scene.theme = Theme::Hud;
    scene.nodes.push_back(std::move(label));
    Rendered render;
    RenderScene(scene, {}, tex, 400, 200, render);
    std::vector<perlin::UiVertex> out;
    for (const auto& batch : render.batches)
        out.insert(out.end(), batch.vertices.begin(), batch.vertices.end());
    return out;
}
int main() {
    McFont::Instance().UseBuiltin();
    Textures tex;
    for (int device = 1; device <= 4; ++device)
        for (float size : {4.0f, 6.4f, 8.0f, 10.0f})
            for (const char* alignment : {"left", "center", "right"}) {
                tex.scale = device;
                SceneNode n;
                n.kind = SceneNode::Text;
                n.x = 10.13f;
                n.y = 10.17f;
                n.w = 340.1f;
                n.h = 20.0f;
                n.size = size;
                n.lineHeight = 9 * size / 8;
                n.align = alignment;
                // Split inside words as well as between them, like Bedrock formatting runs.
                SceneRun r;
                r.text = "Alpha beat Beta - Midfight";
                n.runs = {r};
                auto joined = geometry(n, tex);
                n.runs.clear();
                for (char c : r.text) {
                    SceneRun part;
                    part.text = std::string(1, c);
                    part.colored = "1";
                    part.color = "#ff5555";
                    n.runs.push_back(part);
                }
                auto split = geometry(n, tex);
                if (joined.empty() || joined.size() != split.size()) {
                    std::cerr << "glyph count mismatch\n";
                    return 1;
                }
                for (size_t i = 0; i < joined.size(); ++i)
                    if (!approxEqual(joined[i].x, split[i].x) || !approxEqual(joined[i].y, split[i].y) ||
                        !approxEqual(joined[i].u, split[i].u) || !approxEqual(joined[i].v, split[i].v)) {
                        std::cerr << "geometry depends on color segmentation: " << device << " " << size
                                  << " " << alignment << " vertex " << i << "\n";
                        return 1;
                    }
            }
    std::cout
        << "48 fractional text geometry comparisons passed (4 GUI scales x 4 font sizes x 3 alignments)\n";
}
