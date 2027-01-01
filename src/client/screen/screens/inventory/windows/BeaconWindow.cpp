#include "client/screen/screens/inventory/windows/WindowDrawing.hpp"

#include "client/systems/i18n/Lang.hpp"
#include "client/systems/multiplayer/GameSession.hpp"
#include "client/systems/multiplayer/session/InventoryActions.hpp"

#include <algorithm>

namespace perlin::ui {
    namespace {
        enum class ButtonState { Ready, Disabled, Selected };

        void BeginButton(SceneBuilder& b, int x, int y, ControlRef control, ButtonState state) {
            const char* cls = state == ButtonState::Disabled   ? "bb bevel off"
                              : state == ButtonState::Selected ? "bb bevel on"
                                                               : "bb bevel";
            kit::Begin(b, static_cast<float>(x), static_cast<float>(y), 22, 22, cls, {}, "3").target =
                control;
        }

        class BeaconWindow final : public InventoryWindow {
        public:
            glm::ivec2 Size(const InventoryView&) const override {
                return {230, 219};
            }
            glm::ivec2 PlayerRows(const InventoryView&) const override {
                return {35, 136};
            }
            glm::ivec2 SlotAt(SlotRef) const override {
                return {135, 109};
            }
            void DrawBackground(SceneBuilder& b, const InventoryView&) const override {
                AddSprite(b, "ui_beacon.png", 0, 0, 230, 219, 0, 0);
            }
            void DrawContents(SceneBuilder& b, const InventoryView& view, glm::ivec2 panel) const override {
                DrawContainerSlots(b, view, panel, 1);
                DrawText(b, panel.x + 32, panel.y + 10,
                         "§7" + i18n::TrOr("block.minecraft.beacon.primary", "Primary Power"));
                DrawText(b, panel.x + 133, panel.y + 10,
                         "§7" + i18n::TrOr("block.minecraft.beacon.secondary", "Secondary Power"));
                for (const auto& effect : view.java.beacon) {
                    BeginButton(b, panel.x + effect.x, panel.y + effect.y,
                                {ControlKind::BeaconEffect, effect.id},
                                !effect.enabled   ? ButtonState::Disabled
                                : effect.selected ? ButtonState::Selected
                                                  : ButtonState::Ready);
                    EffectInfo info;
                    if (GetEffectInfo(effect.effect, info))
                        kit::Image(b, 2, 2, 18, 18, "mcres:effect_" + std::string(info.texture) + ".png",
                                   "4");
                    b.End();
                }
                BeginButton(b, panel.x + 164, panel.y + 107, {ControlKind::BeaconConfirm},
                            view.java.beaconConfirm ? ButtonState::Ready : ButtonState::Disabled);
                AddSprite(b, "ui_beacon_marks.png", 0, 0, 18, 18, 2, 2);
                b.End();
                BeginButton(b, panel.x + 190, panel.y + 107, {ControlKind::BeaconCancel}, ButtonState::Ready);
                AddSprite(b, "ui_beacon_marks.png", 18, 0, 18, 18, 2, 2);
                b.End();
                DrawPlayerSlots(b, view, panel);
            }

            std::vector<TooltipLine> Tooltip(ControlRef control, const InventoryView& view) const override {
                if (control.kind == ControlKind::BeaconConfirm)
                    return {{"Done", 0xFFFFFF, false}};
                if (control.kind == ControlKind::BeaconCancel)
                    return {{"Cancel", 0xFFFFFF, false}};
                static constexpr std::pair<int, const char*> names[] = {
                    {1, "Speed"},      {3, "Haste"},    {11, "Resistance"},
                    {8, "Jump Boost"}, {5, "Strength"}, {10, "Regeneration"}};
                constexpr int regeneration = 10, secondaryTier = 3;
                const int effect = control.index & 255, tier = control.index >> 8;
                const auto* name = std::ranges::find(names, effect, &std::pair<int, const char*>::first);
                if (name == std::end(names))
                    return {};
                const bool stronger = tier >= secondaryTier && effect != regeneration;
                return {{std::string(name->second) + (stronger ? " II" : ""), 0xFFFFFF, false}};
            }
            void Press(ControlRef control, const WindowPress& press) const override {
                if (!press.left)
                    return;
                if (control.kind == ControlKind::BeaconConfirm)
                    press.close |= press.live.Inventory().ConfirmBeacon();
                else if (control.kind == ControlKind::BeaconCancel)
                    press.close |= press.live.Inventory().CancelBeacon();
                else if (control.kind == ControlKind::BeaconEffect)
                    press.live.Inventory().SelectBeaconEffect(control.index);
            }
        };

        const BeaconWindow beacon;
    }

    const InventoryWindow& beaconWindow = beacon;
}
