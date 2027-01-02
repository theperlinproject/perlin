#pragma once

#include "client/screen/OverlayScreen.hpp"
#include "client/screen/ScreenHost.hpp"
#include "client/screen/screens/EmoteWheel.hpp"
#include "client/systems/hud/Motion.hpp"

#include <functional>
#include <utility>

namespace perlin::entity {
    class EntityRenderer;
    struct Entity;
}

namespace perlin::screen {
    class EmoteScreen final : public OverlayScreen {
    public:
        EmoteScreen(const Host& host, emotes::Pages& pages, std::function<void()> save)
            : OverlayScreen(Id::Emotes), host(host), pages(pages), save(std::move(save)) {}
        Claim Update(Frame& frame) override;
        bool WantsKeyboard() const {
            return IsOpen() && menu.searching;
        }
        void DrawPreview(entity::EntityRenderer& renderer, const entity::Entity& self, double time, float dt,
                         const motion::Pose& pose) const;

    private:
        const Host& host;
        emotes::Pages& pages;
        std::function<void()> save;
        ui::EmoteWheel wheel{0, 0};
        ui::EmoteMenu menu;
        ui::EmoteTarget highlighted, pressed;
        float scale = 1;
        float grab = -1;
        float scrollRemainder = 0;
    };
}
