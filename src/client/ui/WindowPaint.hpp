#pragma once
#include "client/systems/resources/TextureLoader.hpp"

namespace perlin::ui {
    // A picture that grows from its middle, like the nine slices of Bedrock.
    struct SlicedPicture {
        Texture picture;
        int width = 16, height = 16; // the size that its margin counts in
        int margin = 4;

        bool Empty() const {
            return picture.width <= 0 || picture.height <= 0;
        }
    };

    // The windows are drawn from one picture each, but Bedrock packs change the panel and the slots they are
    // made of. Puts those of a pack in place of the plain ones. Arrows and other art stay as they are.
    bool PaintWindow(const Texture& window, const SlicedPicture& panel, const SlicedPicture& slot,
                     Texture& out);

    // The same with the pictures of the open packs, if one of them has any.
    bool PaintWindowFromPacks(const Texture& window, Texture& out);
}
