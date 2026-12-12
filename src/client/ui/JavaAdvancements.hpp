#pragma once

#include "client/ui/Scene.hpp"

#include <memory>

namespace perlin::java::v763 {
    struct AdvancementTree;
}

namespace perlin::ui {
    class AdvancementPanel {
    public:
        bool Update(std::shared_ptr<const java::v763::AdvancementTree> snapshot, int width, int height,
                    float x, float y, bool pressed, bool down, float wheel);
        SceneDoc Draw(const std::string& title, const std::string& empty, const std::string& done) const;

    private:
        std::shared_ptr<const java::v763::AdvancementTree> tree;
        int guiW = 0;
        int guiH = 0;
        int hovered = -1;
        float offsetX = 0;
        float offsetY = 0;
        float previousX = 0;
        float previousY = 0;
        bool dragging = false;
    };
}
