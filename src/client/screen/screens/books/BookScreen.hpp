#pragma once

#include "client/systems/multiplayer/BookDocument.hpp"
#include "client/ui/TextEdit.hpp"
#include "client/ui/Scene.hpp"
#include <array>
#include <optional>

namespace perlin {
    class TexturePack;
    class ServerPacks;
}
namespace perlin::ui {
    class UiAssets;
    class McFont;
    // A book has its own model and scene. It shares only the modal input owner
    // with server forms; no book content is converted into a server-form JSON.
    struct BookScreenModel {
        book::Document document;
        size_t page = 0;
        int focus = -1; // -2: title, -1: none, >=0: page index
        bool signing = false;
        std::string pendingUrl;
        std::string error;
        TextEdit editor;
        size_t caret = 0;
        std::array<size_t, 2> scroll{};
        bool autoScroll = false;
        struct CaretPoint {
            size_t page, offset;
            float x, y, h;
        };
        std::vector<CaretPoint> carets;
        bool spread = false;
        uint64_t textureGeneration = UINT64_MAX, rootGeneration = UINT64_MAX, serverGeneration = UINT64_MAX;
        std::array<bool, 12> art{};

        void Focus(int field, std::optional<size_t> offset = std::nullopt);
        void Step(int direction);
        bool Edit(const InputManager::Typed& typed);
        bool WantsKeyboard() const {
            return document.editable && focus != -1 && pendingUrl.empty();
        }
        bool Click(std::string_view id, float x, float y);
        SceneDoc Build(int w, int h, bool caretVisible, UiAssets& assets, McFont& font,
                       const TexturePack& textures, const ServerPacks& serverPacks);
    };
}
